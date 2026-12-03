window.espframeNativeCards = {
  makeConnectionCard: ["immich_url", "conn_timeout"],
  makeFrequencyCard: ["interval"],
  makeMemoriesCard: ["photo_source", "memories_window", "memories_fallback"],
  makeFiltersCard: ["photo_source", "immich_filter_support", "album_labels", "excluded_tag_labels"],
  makePortraitPairingCard: ["portrait_pairing", "portrait_pairs_only", "portrait_pairing_range"],
  makeLayoutCard: ["photo_orientation", "display_mode", "transition", "transition_speed"],
  makeMetadataCard: ["show_clock", "photo_metadata_date_enabled", "photo_metadata_location_enabled",
    "photo_metadata_date_format", "photo_metadata_date_taken_format"],
  makeScreenBrightnessCard: ["brightness_day", "brightness_night"],
  makeScreenToneCard: ["base_tone_enabled", "base_tone", "warm_tones_enabled", "warm_tone_intensity", "warm_tone_override"],
  makeNightScheduleCard: ["schedule_enabled", "schedule_on_hour", "schedule_off_hour", "schedule_wake_timeout"],
  makeRotationCard: ["screen_rotation"],
  makeDeveloperCard: ["developer_features_enabled"],
  makeLanguageCard: ["device_language"],
  makeClockCard: ["clock_format", "timezone", "ntp_server_1", "ntp_server_2", "ntp_server_3"],
  makeFrameNameCard: ["frame_name"],
  makeFirmwareCard: [],
  makeBackupCard: [],
  makeDeviceRebootCard: [],
  makeResetCard: [],
};

window.espframeNativeUrl = function (url) {
  if (!/^https?:\/\//.test(url)) return url;
  const hasPath = url.indexOf("/", url.indexOf("://") + 3) >= 0;
  return hasPath && url.endsWith("/api") ? url : url + "/api";
};

function watchAdminStatus(card, path, receive, interval, unavailable) {
  let timer;
  let reading = false;
  let refreshRequested = false;
  let supported = true;

  async function read() {
    clearTimeout(timer);
    if (!card.isConnected) return;
    if (reading) {
      refreshRequested = true;
      return;
    }
    reading = true;
    try {
      if (document.hidden || !card.offsetWidth) return;
      const response = await fetch(path, {
        cache: "no-store", signal: AbortSignal.timeout(2500),
      });
      if (response.ok) {
        const values = await response.json();
        if (card.isConnected) receive(values);
      } else if (unavailable && card.isConnected) {
        supported = response.status !== 404;
        unavailable();
      }
    } catch (_) {
      if (card.isConnected) unavailable?.();
      // The frame can be restarting to apply the saved tunnel settings.
    } finally {
      reading = false;
      if (supported && card.isConnected) timer = setTimeout(read, refreshRequested ? 0 : interval);
      refreshRequested = false;
    }
  }
  timer = setTimeout(read, 0);
  return read;
}

window.espframeWatchWireguard = (card, receive) =>
  watchAdminStatus(card, "/espframe/api/v1/wireguard", receive, 3000);

window.espframeWatchImmich = (card, receive) =>
  watchAdminStatus(card, "/espframe/api/v1/status", receive, 5000, () => receive(null));

window.espframeShowLogs = (() => {
  let active = false;
  let reading = false;
  let timer;
  let boot;
  let after = 0;

  async function read(appendLog) {
    if (!active || reading) return;
    reading = true;
    let delay = 1000;
    try {
      if (document.hidden) return;
      const response = await fetch("/espframe/api/v1/logs?after=" + after, {
        cache: "no-store", signal: AbortSignal.timeout(2500),
      });
      if (!active || !response.ok) return;
      const page = await response.json();
      if (!Number.isInteger(page.boot) || !Array.isArray(page.lines)) return;
      if (boot !== undefined && boot !== page.boot && after !== 0) {
        boot = page.boot;
        after = 0;
        delay = 0;
        return;
      }
      boot = page.boot;
      const initial = after;
      for (const line of page.lines) {
        if (!Number.isInteger(line.id) || line.id <= after || typeof line.message !== "string") continue;
        appendLog(line.message, line.level);
        after = line.id;
      }
      if (page.more === true && after !== initial) delay = 30;
    } catch (_) {
      // The frame can briefly disappear during an update or restart.
    } finally {
      reading = false;
      if (active) timer = setTimeout(() => read(appendLog), delay);
    }
  }

  return (visible, appendLog) => {
    if (visible === active) return;
    active = visible;
    clearTimeout(timer);
    if (active) void read(appendLog);
  };
})();

window.espframeNativeBackupSchema = function (schema) {
  schema.push(
    { group: "photos", field: "portrait_pair_framing", state_keys: ["portrait_pair_framing"] },
    { group: "photos", field: "portrait_pair_divider", state_keys: ["portrait_pair_divider"] }
  );
};

window.espframeNativeBackupDefaults = function (original, migrated) {
  const photos = migrated.photos;
  if (photos && !Object.hasOwn(photos, "portrait_pair_framing") &&
      (original.version < 3 || Object.hasOwn(original, "firmware_updates")) &&
      (typeof photos.portrait_pairing === "boolean" || ["Fill", "Fit"].includes(photos.display_mode))) {
    return { ...migrated, photos: { ...photos, portrait_pair_framing: "Fill" } };
  }
  return migrated;
};

window.espframeNativeAfterReset = async function (mode, address, showBanner) {
  if (mode === "factory") {
    showBanner("Factory reset accepted. Follow the Wi-Fi setup instructions on the frame after it restarts.", "info", 0);
    return;
  }
  showBanner("Settings reset. The frame is restarting…", "info", 0);
  try {
    await window.espframeNativeReconnect(async () => {
      const response = await fetch("/espframe/api/v1/reset", { cache: "no-store", signal: AbortSignal.timeout(2500) });
      if (!response.ok || (await response.json()).status !== "ready") throw Error("reset_pending");
    });
    location.reload();
  } catch (_) {
    if (address && /^(?:\d{1,3}\.){3}\d{1,3}$/.test(address) && address !== location.hostname) {
      location.href = "http://" + address + "/admin";
      return;
    }
    showBanner("Settings reset. Reload this page when the frame reconnects.", "info", 0);
  }
};

window.espframeSyncSettings = function (root, revision, api, getIdentity, readIdentity, applySettings) {
  let timer;
  let reading = false;
  let etag;

  function currentRevision() {
    const focus = document.activeElement;
    if (document.hidden || document.querySelector("dialog[open]") ||
        (root.contains(focus) && focus.matches("input, select, textarea, [contenteditable]")) ||
        [...root.querySelectorAll(".input-group input")].some(input => input.value.trim()))
      return null;
    return revision();
  }

  function schedule(delay = 2000) {
    clearTimeout(timer);
    if (!reading && !document.hidden) timer = setTimeout(read, delay);
  }

  async function read() {
    const startedAt = currentRevision();
    if (startedAt === null) {
      schedule();
      return;
    }
    reading = true;
    const stillCurrent = () => currentRevision() === startedAt;
    try {
      const update = await api.pollConfiguration(etag);
      if (!update || !stillCurrent()) return;
      const name = update.snapshot.values.frame_name;
      const previous = getIdentity();
      const identity = previous && typeof name === "string" && name !== previous.name ? await readIdentity() : null;
      if (!stillCurrent()) return;
      api.useConfigurationSnapshot(update.snapshot);
      const render = applySettings(update.snapshot, identity);
      if (render) refreshSettings(root, render);
      etag = update.etag;
    } catch (_) {
      // Keep showing the current settings while the frame restarts.
    } finally {
      reading = false;
      schedule();
    }
  }
  document.addEventListener("visibilitychange", () => schedule(0));
  schedule();
};

function refreshSettings(root, renderSettings) {
  function disclosures() {
    const result = new Map();
    for (const card of root.querySelectorAll(".card")) {
      const toggle = card.querySelector(".card-toggle");
      if (!toggle) continue;
      const title = toggle.textContent.trim();
      result.set(title, toggle);
      for (const button of card.querySelectorAll(".inline-disclosure-button")) {
        result.set(title + "/" + button.firstElementChild.textContent.trim(), button);
      }
      for (const details of card.querySelectorAll("details")) {
        const summary = details.querySelector("summary");
        if (summary) result.set(title + "/" + summary.textContent.trim(), details);
      }
    }
    return result;
  }

  function expanded(element) {
    return element.tagName === "DETAILS" ? element.open : element.getAttribute("aria-expanded") === "true";
  }

  const focus = document.activeElement;
  const previous = disclosures();
  renderSettings();
  for (const [name, element] of disclosures()) {
    const old = previous.get(name);
    if (!old) continue;
    if (expanded(old) !== expanded(element)) {
      if (element.tagName === "DETAILS") element.open = old.open;
      else element.click();
    }
    if (old === focus) element.focus({ preventScroll: true });
    if (old.tagName === "DETAILS" && old.contains(focus))
      element.querySelector("summary").focus({ preventScroll: true });
  }
}

window.espframeNativePortraitPairing = function (container, field, select, supported, values, save) {
  if (supported.has("portrait_pair_framing")) {
    const labels = { "Follow photo framing": "Follow photo framing", Fill: "Fill each half", Fit: "Fit both full photos" };
    const control = field("Portrait pair framing");
    control.appendChild(select(Object.keys(labels), values.portrait_pair_framing,
      value => save("portrait_pair_framing", value), value => labels[value]));
    container.appendChild(control);
  }
  if (supported.has("portrait_pair_divider")) {
    const control = field("Portrait pair divider");
    control.appendChild(select(["Black", "White"], values.portrait_pair_divider,
      value => save("portrait_pair_divider", value)));
    container.appendChild(control);
  }
};

window.espframeNativeReconnect = async function (readSettings) {
  const wait = ms => new Promise(resolve => setTimeout(resolve, ms));
  await wait(2500);
  for (let attempt = 0; ; ++attempt) {
    try {
      return await readSettings();
    } catch (error) {
      if (attempt >= 4) throw error;
      await wait(1500);
    }
  }
};

window.espframeNativeFirmwareUpload = function (panel, form, image, submit, status, state, refresh) {
  const path = "/api/firmware";
  let loading = false;
  let ready = false;

  panel.querySelector(".inline-disclosure-button").addEventListener("click", async event => {
    if (event.currentTarget.getAttribute("aria-expanded") !== "true" || loading || ready) return;
    loading = true;
    status.textContent = "Checking whether the frame supports firmware uploads…";
    try {
      const response = await fetch("/api/playback", { cache: "no-store", signal: AbortSignal.timeout(2500) });
      if (!response.ok) throw Error("playback_settings_unavailable");
      const { firmware_update, board_revision } = await response.json();
      ready = firmware_update === true && /^v[123]$/.test(board_revision);
      image.disabled = submit.disabled = !ready;
      status.textContent = ready ? `Choose ${board_revision}-ota.bin for this frame.` :
        "Install an update-capable factory image over USB first.";
    } catch (_) {
      status.textContent = "Could not check upload availability. Reopen this panel to retry.";
    } finally {
      loading = false;
    }
  });

  const sameImage = (image, target) => image?.offset === target.offset && image.elf_sha256 === target.elf_sha256;

  async function confirmBoot(target) {
    const deadline = performance.now() + 60_000;
    while (performance.now() < deadline) {
      await new Promise(resolve => setTimeout(resolve, 1200));
      try {
        const response = await fetch(path, { cache: "no-store", signal: AbortSignal.timeout(2000) });
        if (!response.ok) continue;
        const result = await response.json();
        if (sameImage(result.running, target) && result.boot_verified === true) {
          return "Firmware updated. The frame passed its startup checks.";
        }
        if (result.running && !sameImage(result.running, target) && sameImage(result.rejected, target)) {
          return "The frame returned to its previous firmware during startup.";
        }
      } catch (_) {
        // The frame is briefly unreachable while it restarts.
      }
    }
    return "Startup could not be confirmed. Reload frame settings when the frame reconnects.";
  }

  form.onsubmit = async event => {
    event.preventDefault();
    const file = image.files[0];
    if (!ready || !file || submit.disabled) return;
    if (state.firmware_checking || state.firmware_installing || state.firmware_uploading || state.c6_firmware_installing) {
      status.textContent = "Wait for the current firmware operation to finish.";
      return;
    }
    state.firmware_uploading = image.disabled = submit.disabled = true;
    refresh();
    status.textContent = "Checking and installing firmware…";
    try {
      const response = await fetch(path, { method: "POST", headers: { "Content-Type": "application/octet-stream" }, body: file });
      if (!response.ok) throw Error(await response.text());
      const { staged, target } = await response.json();
      if (!staged) throw Error("The frame did not confirm the update.");
      image.value = "";
      status.textContent = "Update ready. Waiting for the frame to finish startup…";
      status.textContent = Number.isInteger(target?.offset) && /^[0-9a-f]{64}$/.test(target.elf_sha256)
        ? await confirmBoot(target) : "Update ready. Reload frame settings after the frame restarts.";
    } catch (error) {
      status.textContent = error.message || "Could not upload the firmware image.";
    } finally {
      state.firmware_uploading = image.disabled = submit.disabled = false;
      refresh();
    }
  };
};

window.espframeNativeWifiFirmware = function (card, state, refresh, showBanner) {
  const path = "/api/firmware/wifi";
  let requestInFlight = false;
  let pendingVersion = "";
  let timer;

  function schedule() {
    clearTimeout(timer);
    if (card.isConnected) timer = setTimeout(read, 3000);
  }

  async function read() {
    if (!card.isConnected || requestInFlight) return;
    try {
      const response = await fetch(path, { cache: "no-store", signal: AbortSignal.timeout(2500) });
      if (!response.ok) throw Error("wifi_firmware_unavailable");
      const wifi = await response.json();
      if (!card.isConnected || requestInFlight) return;
      state.c6_current_firmware = wifi.current;
      state.c6_available_firmware = wifi.latest;
      state.c6_firmware_checking = wifi.status === "checking";
      state.c6_firmware_installing = wifi.status === "installing";
      const verified = pendingVersion && wifi.current === pendingVersion;
      const failed = wifi.status === "failed" || (pendingVersion && wifi.status === "ready" && !verified);
      if (verified) showBanner("WiFi firmware update complete.", "success");
      if (verified || failed || wifi.status === "unavailable") pendingVersion = "";
      if (pendingVersion) state.c6_firmware_installing = true;
      state.c6_update_status = failed ? "Could not install the WiFi firmware update." :
        wifi.status === "unavailable" ? "Could not check WiFi firmware." :
        wifi.status === "ready" ? "Up-to-date" : "";
      refresh();
    } catch (_) {
      // Installing Wi-Fi firmware temporarily disconnects the frame.
    } finally {
      schedule();
    }
  }

  setTimeout(read, 0);
  return async install => {
    if (requestInFlight || state.firmware_uploading || !card.isConnected) return;
    requestInFlight = true;
    state.c6_firmware_installing = install;
    state.c6_firmware_checking = !install;
    refresh();
    try {
      const response = await fetch(path, {
        method: "POST", headers: { "Content-Type": "text/plain" }, body: install ? "install" : "check",
        signal: AbortSignal.timeout(4000),
      });
      if (!response.ok) throw Error("wifi_firmware_request_failed");
      pendingVersion = install ? state.c6_available_firmware : "";
    } catch (_) {
      state.c6_firmware_checking = false;
      state.c6_firmware_installing = false;
      state.c6_update_status = "Could not start the WiFi firmware request.";
      refresh();
    } finally {
      requestInFlight = false;
      schedule();
    }
  };
};

window.espframeNativeFirmware = function (card, state, refreshUi, compareVersions, showBanner) {
  const path = "/api/firmware/releases";
  const versionPattern = /^v\d+\.\d+\.\d+(?:-preview\.\d+)?$/;
  let supported = false;
  let requestInFlight = false;
  let selectedVersion = "";
  let requestGeneration = 0;
  let observedRelease = false;
  let timer;

  function schedule() {
    clearTimeout(timer);
    if (card.isConnected) timer = setTimeout(read, 3000);
  }

  async function read() {
    if (!card.isConnected || requestInFlight) return;
    const generation = requestGeneration;
    const isCurrent = () => card.isConnected && generation === requestGeneration;
    try {
      const response = await fetch(path, { cache: "no-store", signal: AbortSignal.timeout(2500) });
      if (!response.ok) throw Error("release_status_unavailable");
      const release = await response.json();
      if (!isCurrent()) return;
      supported = release.available === true;
      state.installed_version = typeof release.current === "string" ? release.current : "";
      const preview = state.installed_version.includes("-preview.");
      state.firmware_version_options = Array.isArray(release.versions) ? release.versions
        .filter(version => typeof version === "string" && versionPattern.test(version) &&
          version.includes("-preview.") === preview)
        .map(version => ({ version })) : [];
      state.firmware_versions_loaded = true;
      state.latest_version = state.firmware_version_options[0]?.version || "";
      state.update_available = compareVersions(state.latest_version, state.installed_version) > 0;
      state.firmware_checking = release.status === "checking";
      state.firmware_installing = release.status === "installing" || release.status === "restarting";
      state.firmware_install_error = release.status === "unavailable" ? "Could not check for a firmware update." :
        release.status === "failed" ? "The frame could not install that release." :
        supported ? "" : "Release updates require versioned native firmware.";
      if (selectedVersion && selectedVersion === state.installed_version) {
        const boot = await fetch("/api/firmware", { cache: "no-store", signal: AbortSignal.timeout(2500) });
        const verified = boot.ok && (await boot.json()).boot_verified === true;
        if (!isCurrent()) return;
        if (verified) {
          selectedVersion = "";
          showBanner("Firmware update complete.", "success");
        } else {
          state.firmware_installing = true;
        }
      } else if (selectedVersion && release.status === "idle") {
        selectedVersion = "";
        state.firmware_install_error = "The frame restarted on the previous firmware.";
      }
      if (release.status === "failed" || release.status === "unavailable") selectedVersion = "";
      refreshUi();
      const shouldCheck = !observedRelease && supported && release.status === "idle";
      observedRelease = true;
      if (shouldCheck) void request("");
    } catch (_) {
      if (!isCurrent()) return;
      supported = false;
      state.firmware_checking = false;
      state.firmware_installing = !!selectedVersion;
      state.firmware_install_error = selectedVersion ? "" : "Firmware release information is unavailable.";
      refreshUi();
    } finally {
      if (isCurrent()) schedule();
    }
  }

  async function request(version) {
    if (!card.isConnected || !supported || requestInFlight || state.firmware_uploading) return false;
    ++requestGeneration;
    requestInFlight = true;
    clearTimeout(timer);
    state.firmware_install_error = "";
    state.firmware_checking = !version;
    state.firmware_installing = !!version;
    refreshUi();
    try {
      const response = await fetch(path, {
        method: "POST", headers: { "Content-Type": "text/plain" }, body: version,
        signal: AbortSignal.timeout(4000),
      });
      if (!response.ok) throw Error("release_request_failed");
      selectedVersion = version;
    } catch (_) {
      state.firmware_checking = false;
      state.firmware_installing = false;
      state.firmware_install_error = "Could not start the firmware request.";
      refreshUi();
      schedule();
      return false;
    } finally {
      requestInFlight = false;
    }
    await read();
    return true;
  }

  // Rendering attaches the card to its tab before the first status read.
  setTimeout(read, 0);
  return { request, isAvailable: () => supported };
};
