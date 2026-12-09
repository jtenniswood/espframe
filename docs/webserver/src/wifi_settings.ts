  interface WifiSettings {
    primary_ssid: string;
    backup_ssid: string;
    primary_password_saved: boolean;
    backup_password_saved: boolean;
  }

  var wifiSettings: WifiSettings | null = null;
  var wifiSettingsChanged = false;
  var nearbyWifiNetworks: string[] | null = null;

  async function requestWifiSettings(form?: URLSearchParams): Promise<WifiSettings> {
    var response = await fetch("/espframe/api/v1/wifi", form ? {
      cache: "no-store", method: "POST",
      headers: { "Content-Type": "application/x-www-form-urlencoded" }, body: form.toString()
    } : { cache: "no-store" });
    if (!response.ok) {
      var message = response.status === 400 || response.status === 409 ? await response.text() : "";
      throw new Error(message || "Wi-Fi settings are unavailable. Please retry.");
    }
    var data: unknown = await response.json();
    if (!isObject(data) || typeof data.primary_ssid !== "string" || typeof data.backup_ssid !== "string") {
      throw new Error("Wi-Fi settings are unavailable.");
    }
    return {
      primary_ssid: data.primary_ssid, backup_ssid: data.backup_ssid,
      primary_password_saved: data.primary_password_saved === true,
      backup_password_saved: data.backup_password_saved === true
    };
  }

  async function loadWifiSettings(): Promise<void> {
    try {
      wifiSettings = await requestWifiSettings();
      if (rendered) renderSettingsAfterEditing();
    } catch (_) {
      // Older firmware has no Wi-Fi settings endpoint.
    }
  }

  function makeWifiSettingsCard(): HTMLElement | null {
    if (!wifiSettings) return null;
    var body = el("div", "fw-body");
    var status = el("p", "field-hint");
    var scanStatus = el("p", "field-hint");
    var feedback = el("div");
    feedback.style.flex = "1 1 180px";
    feedback.hidden = true;
    feedback.append(scanStatus, status);
    [scanStatus, status].forEach(function (message) {
      message.hidden = true;
      message.style.margin = "0";
      message.setAttribute("role", "status");
    });
    function showFeedback(element: HTMLElement, message: string): void {
      element.textContent = message;
      element.hidden = !message;
      feedback.hidden = !scanStatus.textContent && !status.textContent;
    }
    if (wifiSettingsChanged) showFeedback(status, "Network saved. Restart the frame to apply the change.");
    var editingBackup = false;
    var profile = segmentedControl(["Primary", "Backup"], "Primary", function (selection) {
      var next = selection === "Backup";
      if (editingBackup === next) return;
      editingBackup = next;
      showProfile();
    });
    profile.id = "wifi-profile";
    profile.style.borderRadius = "var(--action-r)";
    profile.setAttribute("role", "group");
    profile.setAttribute("aria-label", "Network to change");
    var profileField = field("Network to change");
    profileField.appendChild(profile);
    var backupProfile = profile.lastElementChild as HTMLButtonElement;
    var nearby = document.createElement("select");
    nearby.id = "wifi-network";
    var ssid = document.createElement("input");
    ssid.id = "wifi-ssid";
    ssid.type = "text";
    ssid.spellcheck = false;
    ssid.autocomplete = "off";
    ssid.required = true;
    var password = document.createElement("input");
    password.id = "wifi-password";
    password.type = "password";
    password.autocomplete = "new-password";
    password.placeholder = "Leave blank if this network has no password";
    var passwordHint = el("p", "field-hint");
    passwordHint.textContent = "Type a new password to replace the saved one.";
    var keepSavedPassword = false;
    var manualField = wifiField("Network name (SSID)", ssid);

    function savedSsid(): string {
      return editingBackup ? wifiSettings.backup_ssid : wifiSettings.primary_ssid;
    }

    function populateNetworks(selected: string): void {
      var current = savedSsid();
      var names = Array.from(new Set((current ? [current] : []).concat(nearbyWifiNetworks || [])));
      nearby.replaceChildren(new Option("Enter a network name", "-1"));
      names.forEach(function (name, index) { nearby.add(new Option(name, String(index))); });
      nearby.value = String(names.indexOf(selected));
      manualField.hidden = nearby.value !== "-1";
    }

    async function scanNetworks(): Promise<void> {
      scan.disabled = true;
      showFeedback(scanStatus, "Looking for nearby networks…");
      try {
        var response = await fetch("/espframe/api/v1/wifi/networks", { method: "POST", cache: "no-store" });
        if (!response.ok) throw new Error();
        var data = await response.json();
        if (!Array.isArray(data.networks)) throw new Error();
        nearbyWifiNetworks = data.networks.filter(function (name) { return typeof name === "string" && name.length > 0; });
        populateNetworks(nearby.value === "-1" ? "" : ssid.value);
        showFeedback(scanStatus, nearbyWifiNetworks.length ? "" : "No nearby networks found. You can enter the name manually.");
      } catch (_) {
        showFeedback(scanStatus, "Couldn’t list nearby networks. You can enter the name manually.");
      } finally {
        scan.disabled = false;
      }
    }

    var scan = button(nativeAdmin ? "Scan networks" : "List networks", "btn btn-secondary", scanNetworks);
    [ "focus", "beforeinput" ].forEach(function (event) {
      password.addEventListener(event, function () { if (keepSavedPassword) password.select(); });
    });
    password.addEventListener("input", function () {
      keepSavedPassword = false;
      passwordHint.hidden = true;
    });
    ssid.addEventListener("input", function () {
      if (keepSavedPassword && ssid.value !== savedSsid()) {
        keepSavedPassword = false;
        password.value = "";
        passwordHint.hidden = true;
      }
    });
    nearby.addEventListener("change", function () {
      manualField.hidden = nearby.value !== "-1";
      ssid.value = manualField.hidden ? nearby.selectedOptions[0].textContent : "";
      showPassword();
      if (!manualField.hidden) ssid.focus();
    });

    var save = button("Save network", "btn btn-primary", function () { void saveProfile(editingBackup ? "backup" : "primary"); });
    var remove = button("Remove backup", "btn btn-secondary", function () { void saveProfile("remove_backup"); });
    var restart = button("Restart frame", "btn btn-secondary", async function () {
      restart.disabled = true;
      showFeedback(status, "Restarting. If the frame can’t connect, wait about 90 seconds and join the setup hotspot shown on its screen to correct the Wi-Fi details.");
      try {
        await apiClient.waitForWrites();
        await rebootFrame();
      } catch (_) {
        showFeedback(status, "Network saved. Choose Restart frame to try again.");
        restart.disabled = false;
      }
    });

    function showPassword(): void {
      keepSavedPassword = !!ssid.value && ssid.value === savedSsid() &&
        (editingBackup ? wifiSettings.backup_password_saved : wifiSettings.primary_password_saved);
      password.value = keepSavedPassword ? "••••••••" : "";
      passwordHint.hidden = !keepSavedPassword;
    }

    function showProfile(): void {
      ssid.value = savedSsid();
      populateNetworks(ssid.value);
      showPassword();
      backupProfile.disabled = !wifiSettings.primary_ssid;
      backupProfile.style.opacity = backupProfile.disabled ? ".35" : "";
      remove.hidden = !editingBackup || !wifiSettings.backup_ssid;
      restart.hidden = !wifiSettingsChanged;
    }

    async function saveProfile(selected: string): Promise<void> {
      if (!ssid.value && selected !== "remove_backup") {
        showFeedback(status, "Choose a Wi-Fi network or enter its name.");
        ssid.focus();
        return;
      }
      var form = new URLSearchParams({ profile: selected });
      if (selected !== "remove_backup") {
        form.set("ssid", ssid.value);
        if (keepSavedPassword) form.set("keep_password", "1");
        else form.set("password", password.value);
      }
      var controls = [...profile.children as HTMLCollectionOf<HTMLButtonElement>, nearby, ssid, password, save, remove, restart];
      controls.forEach(function (control) { control.disabled = true; });
      try {
        wifiSettings = await requestWifiSettings(form);
        wifiSettingsChanged = true;
        showFeedback(status, "Network saved. Restart the frame to apply the change.");
        showProfile();
      } catch (error) {
        showFeedback(status, error instanceof Error ? error.message : "Could not save the network.");
      } finally {
        controls.forEach(function (control) { control.disabled = control === backupProfile && !wifiSettings.primary_ssid; });
      }
    }

    function wifiField(label: string, input: HTMLInputElement | HTMLSelectElement): HTMLElement {
      var row = field(label);
      row.querySelector("label").htmlFor = input.id;
      row.appendChild(input);
      return row;
    }

    var actions = el("div", "frame-name-row");
    actions.style.justifyContent = "flex-end";
    actions.style.flexWrap = "wrap";
    var networkActions = el("div", "frame-name-row");
    networkActions.style.justifyContent = "flex-end";
    networkActions.append(scan, save);
    actions.append(remove, restart, networkActions);
    var footer = el("div", "frame-name-row mt-12");
    footer.style.justifyContent = "flex-end";
    footer.style.flexWrap = "wrap";
    footer.append(feedback, actions);
    var explanation = makeSettingInfoBanner("The frame tries the primary network first. The backup is used if it can’t connect.");
    explanation.style.marginBottom = "0";
    var passwordField = wifiField("Password", password);
    passwordField.appendChild(passwordHint);
    body.append(explanation, profileField, wifiField("Wi-Fi network", nearby),
      manualField, passwordField, footer);
    showProfile();
    var card = makeCollapsibleCard("Wi-Fi", body, !wifiSettingsChanged);
    card.querySelector(".card-toggle").addEventListener("click", function () {
      if (!card.classList.contains("collapsed") && nearbyWifiNetworks === null && !scan.disabled) void scanNetworks();
    });
    return card;
  }
