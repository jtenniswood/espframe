import { button, el, field } from "./shared_controls";

const releasesPath = "/api/firmware/releases";
const versionPattern = /^v\d+\.\d+\.\d+(?:-preview\.\d+)?$/;
interface ReleaseStatus {
  current: string;
  versions: string[];
  status: string;
  available: boolean;
}

const messages: Record<string, string> = {
  checking: "Checking for updates…",
  unavailable: "Could not check for native firmware releases.",
  installing: "Downloading and installing firmware…",
  restarting: "Waiting for the frame to restart…",
  failed: "The frame could not install that release.",
};

function newer(candidate: string, current: string): boolean {
  if (!versionPattern.test(current) || candidate.includes("-preview.") !== current.includes("-preview.")) return false;
  const parts = (version: string) => version.match(/\d+/g)!.map(Number);
  const installed = parts(current);
  for (const [index, number] of parts(candidate).entries()) {
    if (number !== installed[index]) return number > installed[index];
  }
  return false;
}

export function nativeFirmwarePanel(): HTMLElement {
  const panel = el("div", "native-firmware");
  const label = (name: string) => {
    const row = el("div", "fw-row");
    const value = el("span", "fw-label");
    value.textContent = "—";
    row.append(name, value);
    panel.append(row);
    return value;
  };
  const current = label("Current");
  const available = label("Available");
  const status = el("p", "fw-status");
  status.setAttribute("role", "status");
  const check = button("Check for Update", "btn btn-secondary btn-sm");
  const install = button("Install Update", "btn btn-primary btn-sm");
  const installed = button("Install version", "btn btn-secondary btn-sm");
  const actions = el("div", "fw-actions");
  actions.append(check, install);
  panel.append(actions);

  const history = field("Previous versions");
  const versions = el("select", "select");
  versions.setAttribute("aria-label", "Previous versions");
  history.append(versions, installed);
  panel.append(history, status);

  let latest = "";
  let posting = false;
  let generation = 0;
  let timer: number | undefined;
  let target = "";

  function clearActions() {
    check.disabled = true;
    install.hidden = true;
    history.hidden = true;
  }

  function show(release: ReleaseStatus) {
    current.textContent = release.current || "Unknown";
    latest = release.versions[0] || "";
    available.textContent = latest || "—";
    const updating = ["checking", "installing", "restarting"].includes(release.status);
    const update = latest && newer(latest, release.current);
    check.disabled = !release.available || updating || posting;
    install.hidden = !update;
    install.disabled = check.disabled;
    const previous = release.versions.filter(version => version !== release.current && !(update && version === latest));
    const oldOptions = Array.from(versions.options, option => option.value);
    if (previous.join("|") !== oldOptions.join("|"))
      versions.replaceChildren(...previous.map(version => new Option(version)));
    history.hidden = !previous.length;
    installed.disabled = check.disabled;
    if (target && target === release.current) {
      status.textContent = "Firmware updated.";
      target = "";
    } else {
      status.textContent = messages[release.status] || (release.available ? "" : "Release updates require a versioned native build.");
    }
  }

  async function refresh() {
    const started = generation;
    if (!panel.isConnected || posting) return;
    try {
      if (document.hidden) return;
      const response = await fetch(releasesPath, { cache: "no-store", signal: AbortSignal.timeout(2500) });
      if (!response.ok) throw new Error("release_status_unavailable");
      const release: ReleaseStatus = await response.json();
      release.versions = Array.isArray(release.versions) ? release.versions.filter(version => versionPattern.test(version)) : [];
      if (started === generation) show(release);
    } catch (_) {
      if (started !== generation) return;
      clearActions();
      status.textContent = target ? "Waiting for the frame to come back…" : "Firmware release information is unavailable.";
    } finally {
      if (started === generation && panel.isConnected) timer = window.setTimeout(refresh, 3000);
    }
  }

  async function request(version: string) {
    if (posting) return;
    ++generation;
    posting = true;
    window.clearTimeout(timer);
    clearActions();
    status.textContent = version ? messages.installing : messages.checking;
    try {
      const response = await fetch(releasesPath, {
        method: "POST",
        headers: { "Content-Type": "text/plain" },
        body: version,
        signal: AbortSignal.timeout(4000),
      });
      if (!response.ok) throw new Error("release_request_failed");
      target = version;
      posting = false;
      await refresh();
    } catch (_) {
      posting = false;
      status.textContent = "Could not start the request. Check the frame connection and try again.";
      if (panel.isConnected) timer = window.setTimeout(refresh, 3000);
    }
  }

  check.onclick = () => void request("");
  install.onclick = () => void request(latest);
  installed.onclick = () => void request(versions.value);
  clearActions();
  timer = window.setTimeout(refresh, 0);
  return panel;
}
