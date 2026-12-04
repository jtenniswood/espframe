window.espframeTailscaleSettings = function ({
  el, makeInlineDisclosure, setStatus, toggleSettingRow, updateConnectionBadge,
  card, updateHeaderBadge, wireguardSelected, lockWireguard,
}) {
  const path = "/espframe/api/v1/tailscale";
  const sessionKey = "espframe-tailscale-enrollment";
  const session = sessionStorage.getItem(sessionKey) ||
    Array.from(crypto.getRandomValues(new Uint8Array(16)), value => value.toString(16).padStart(2, "0")).join("");
  sessionStorage.setItem(sessionKey, session);
  const headers = { "X-Espframe-Enrollment": session };

  const section = el("div", "wireguard");
  const badge = el("div", "disclosure-badge");
  badge.id = "tailscale-status";
  const hint = el("div", "field-hint");
  hint.hidden = true;
  hint.textContent = "Turn off WireGuard to use Tailscale.";
  const feedback = el("div", "status mb-12");
  feedback.setAttribute("role", "status");
  function externalAction(label, style) {
    const link = el("a", "btn btn-sm " + style);
    link.textContent = label;
    link.target = "_blank";
    link.rel = "noopener noreferrer";
    link.style.display = "inline-block";
    link.style.textDecoration = "none";
    return link;
  }

  const details = el("div");
  const status = el("p", "field-hint");
  const immich = el("p", "field-hint");
  const actions = el("div", "backup-row");
  const login = externalAction("Sign in with Tailscale", "btn-primary");
  const loginControl = el("span");
  loginControl.hidden = true;
  loginControl.append(login);
  const machines = externalAction("Open Tailscale Machines", "btn-secondary");
  machines.href = "https://login.tailscale.com/admin/machines";
  const machinesControl = el("span");
  machinesControl.hidden = true;
  machinesControl.append(machines);
  const retry = el("button", "btn btn-secondary btn-sm");
  retry.type = "button";
  retry.textContent = "Get sign-in link";
  actions.append(loginControl, machinesControl, retry);
  details.append(status, immich, actions);
  const disclosure = makeInlineDisclosure("Tailscale Settings", details, false);
  const disclosureButton = disclosure.querySelector("button");

  let current;
  let timer;
  let reading = false;
  let posting = false;
  let revision = 0;
  const options = {
    label: "Connect through Tailscale",
    disabled: true,
    getValue: () => !!current?.enabled,
    setValue() {},
    onChange: next => {
      syncControls();
      if (!next && current?.state === "connected" &&
          !window.confirm("Disconnect this frame from Tailscale? It will need to sign in again.")) return;
      if (next && !disclosure.classList.contains("open")) disclosureButton.click();
      void send(next ? "connect" : "disconnect");
    },
  };
  const { field, toggle } = toggleSettingRow(options);
  const controls = el("div", "inline-disclosure-right");
  toggle.replaceWith(controls);
  controls.append(badge, toggle);
  field.append(hint);
  section.append(field, disclosure, feedback);

  const labels = {
    waiting_wifi: "Waiting for Wi-Fi and the clock.",
    connecting: "Connecting to Tailscale.",
    needs_login: "Sign in on Tailscale’s website, then return here.",
    auth_failed: "If your tailnet requires device approval, approve the frame in Machines.",
    error: "Could not connect to Tailscale.",
    changing: "Applying Tailscale settings.",
  };
  const immichLabels = {
    needs_url: "Set the Immich URL above to the server’s tailnet address.",
    checking: "Checking Immich…",
    reachable: "Immich is reachable.",
    rejected: "Immich rejected the connection. Check the API key.",
    unreachable: "Could not reach Immich. Check its URL and your tailnet access rules.",
  };

  function syncControls() {
    const blocked = current?.state === "wireguard" || (!current?.enabled && wireguardSelected());
    const enabled = !!current?.enabled;
    options.disabled = !current || blocked || posting || current.state === "changing";
    toggle.classList.toggle("on", enabled);
    toggle.tabIndex = options.disabled ? -1 : 0;
    toggle.style.opacity = options.disabled ? ".35" : "";
    toggle.style.cursor = options.disabled ? "not-allowed" : "";
    toggle.setAttribute("aria-checked", String(enabled));
    toggle.setAttribute("aria-disabled", String(options.disabled));
    hint.hidden = !blocked;
    disclosure.style.display = enabled || posting ? "" : "none";
    const connected = current?.state === "connected";
    updateConnectionBadge(badge, enabled, connected);
    updateHeaderBadge(enabled, connected);
    lockWireguard(!current || enabled || posting || current.state === "changing", !current);
  }

  function render(value) {
    current = value;
    syncControls();
    const connected = current.state === "connected";
    status.textContent = connected ? current.address || "Connected" : labels[current.state] || "";
    status.hidden = !status.textContent;
    immich.textContent = connected ? immichLabels[current.immich] || "" : "";
    immich.hidden = !immich.textContent;
    let approvedLink;
    try {
      const url = new URL(current.login_url);
      if (current.state === "needs_login" && url.origin === "https://login.tailscale.com" && !url.username && !url.password)
        approvedLink = url.href;
    } catch (_) {
      // The login URL is only present while the enrollment tab needs it.
    }
    if (approvedLink) login.href = approvedLink;
    else login.removeAttribute("href");
    loginControl.hidden = !approvedLink;
    machinesControl.hidden = current.state !== "auth_failed";
    retry.hidden = !!approvedLink || !["needs_login", "auth_failed", "error"].includes(current.state);
    retry.textContent = current.state === "needs_login" ? "Get sign-in link" : "Try again";
  }

  function schedule(delay = 0) {
    clearTimeout(timer);
    if (section.isConnected) timer = setTimeout(read, delay);
  }

  async function read() {
    if (!section.isConnected || reading || posting) return;
    reading = true;
    const start = revision;
    try {
      if (document.hidden || !(card || section).offsetWidth) return;
      const response = await fetch(path, { headers, cache: "no-store", signal: AbortSignal.timeout(2500) });
      if (!response.ok) throw Error("Tailscale status");
      const state = await response.json();
      if (section.isConnected && start === revision) render(state);
    } catch (_) {
      // Retry when the frame is reachable.
    } finally {
      reading = false;
      if (start === revision) {
        schedule(!current || current.state === "changing" ? 800 : 3000);
      } else if (!posting) {
        // The POST's scheduled read may have returned while this read was still in flight.
        schedule();
      }
    }
  }

  async function send(action) {
    if (posting || options.disabled) return;
    posting = true;
    ++revision;
    syncControls();
    loginControl.hidden = true;
    login.removeAttribute("href");
    setStatus(feedback, "");
    try {
      const response = await fetch(path, {
        method: "POST", headers: { ...headers, "Content-Type": "text/plain" },
        body: action, signal: AbortSignal.timeout(3000),
      });
      if (!response.ok) throw Error("Tailscale request");
      render({ ...current, state: "changing" });
    } catch (_) {
      setStatus(feedback, "Could not change the Tailscale connection.", "red");
    } finally {
      posting = false;
      syncControls();
      schedule();
    }
  }

  retry.addEventListener("click", () => void send("connect"));
  disclosureButton.addEventListener("click", () => schedule());
  syncControls();
  setTimeout(read, 0);
  return { element: section, refresh: schedule };
};
