  interface WifiSettings {
    primary_ssid: string;
    backup_ssid: string;
  }

  var wifiSettings: WifiSettings | null = null;
  var wifiSettingsChanged = false;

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
    return { primary_ssid: data.primary_ssid, backup_ssid: data.backup_ssid };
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
    var body = el("div");
    var help = el("p");
    help.textContent = "The frame prefers the primary network. Restart after saving to apply changes.";
    var status = el("p");
    status.setAttribute("role", "status");
    if (wifiSettingsChanged) status.textContent = "Wi-Fi settings saved. Restart the frame to apply them.";
    var profile = document.createElement("select");
    profile.id = "wifi-profile";
    profile.add(new Option("Primary network", "primary"));
    profile.add(new Option("Backup network", "backup"));
    profile.options[1].disabled = !wifiSettings.primary_ssid;
    var ssid = document.createElement("input");
    ssid.id = "wifi-ssid";
    ssid.required = true;
    var password = document.createElement("input");
    password.id = "wifi-password";
    password.type = "password";
    password.autocomplete = "new-password";
    password.placeholder = "Leave blank for an open network";

    var save = button("Save network", "btn btn-primary", function () { void saveProfile(profile.value); });
    var remove = button("Remove backup", "btn btn-secondary", function () { void saveProfile("remove_backup"); });
    var restart = button("Restart frame", "btn btn-secondary", async function () {
      restart.disabled = true;
      status.textContent = "Restarting. Find the frame at its address on the new network. If it cannot connect, join the setup hotspot shown on the frame.";
      try {
        await apiClient.waitForWrites();
        await rebootFrame();
      } catch (_) {
        status.textContent = "Wi-Fi settings are saved. Use the restart button to retry.";
        restart.disabled = false;
      }
    });

    function showProfile(): void {
      ssid.value = profile.value === "primary" ? wifiSettings.primary_ssid : wifiSettings.backup_ssid;
      password.value = "";
      profile.options[1].disabled = !wifiSettings.primary_ssid;
      remove.hidden = profile.value !== "backup" || !wifiSettings.backup_ssid;
      restart.hidden = !wifiSettingsChanged;
    }

    async function saveProfile(selected: string): Promise<void> {
      if (!ssid.value && selected !== "remove_backup") {
        status.textContent = "Enter the Wi-Fi network name.";
        ssid.focus();
        return;
      }
      var form = new URLSearchParams({ profile: selected });
      if (selected !== "remove_backup") {
        form.set("ssid", ssid.value);
        form.set("password", password.value);
      }
      var controls = [profile, ssid, password, save, remove, restart];
      controls.forEach(function (control) { control.disabled = true; });
      try {
        wifiSettings = await requestWifiSettings(form);
        wifiSettingsChanged = true;
        status.textContent = "Wi-Fi settings saved. Restart the frame to apply them.";
        showProfile();
      } catch (error) {
        status.textContent = error instanceof Error ? error.message : "Could not save the network.";
      } finally {
        controls.forEach(function (control) { control.disabled = false; });
      }
    }

    function field(label: string, input: HTMLInputElement | HTMLSelectElement): HTMLElement {
      var row = el("div", "row");
      var caption = document.createElement("label");
      caption.htmlFor = input.id;
      caption.textContent = label;
      row.append(caption, input);
      return row;
    }

    profile.addEventListener("change", showProfile);
    var actions = el("div", "frame-name-row");
    actions.append(save, remove, restart);
    body.append(help, field("Network to edit", profile), field("Wi-Fi name (SSID)", ssid),
      field("Password", password), actions, status);
    showProfile();
    return makeCollapsibleCard("Wi-Fi", body, !wifiSettingsChanged);
  }
