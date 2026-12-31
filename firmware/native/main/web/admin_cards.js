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
  makeWifiSettingsCard: [],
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

function watchAdminStatus(card, path, receive, interval, unavailable, headers) {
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
        headers, cache: "no-store", signal: AbortSignal.timeout(2500),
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
    { group: "photos", field: "photo_order", state_keys: ["photo_order"] },
    { group: "photos", field: "single_portrait_framing", state_keys: ["single_portrait_framing"] },
    { group: "photos", field: "portrait_pair_framing", state_keys: ["portrait_pair_framing"] },
    { group: "photos", field: "portrait_pair_divider", state_keys: ["portrait_pair_divider"] },
    { group: "screen", field: "text_shadow_level", state_keys: ["text_shadow_level"] },
    { group: "metadata", field: "show_location", state_keys: ["photo_metadata_location_enabled"] },
    { group: "metadata", field: "location_format", state_keys: ["photo_metadata_location_format"] }
  );
};

window.espframeNativeBackupDefaults = function (original, migrated) {
  const photos = migrated.photos;
  if (photos && !Object.hasOwn(photos, "portrait_pair_framing") &&
      (original.version < 3 || Object.hasOwn(original, "firmware_updates")) &&
      (typeof photos.portrait_pairing === "boolean" || ["Fill", "Fit"].includes(photos.display_mode))) {
    migrated = { ...migrated, photos: { ...photos, portrait_pair_framing: "Fill" } };
  }
  const screen = migrated.screen;
  const legacyShadow = screen?.text_shadow_strength;
  if (Number.isInteger(legacyShadow) && legacyShadow >= 0 && legacyShadow <= 100 &&
      !Object.hasOwn(screen, "text_shadow_level")) {
    migrated = { ...migrated, screen: { ...screen, text_shadow_level: Math.round(legacyShadow * 70 / 100) } };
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

window.espframeNativeWifiFirmware = function (card, state, refresh, showBanner) {
  const path = "/api/firmware/wifi";
  let requestInFlight = false;
  let requestGeneration = 0;
  let pendingVersion = "";
  let timer;

  function schedule() {
    clearTimeout(timer);
    if (card.isConnected) timer = setTimeout(read, 3000);
  }

  async function read() {
    if (!card.isConnected || requestInFlight) return;
    const generation = requestGeneration;
    try {
      if (document.hidden) return;
      const response = await fetch(path, { cache: "no-store", signal: AbortSignal.timeout(2500) });
      if (!response.ok) throw Error("wifi_firmware_unavailable");
      const wifi = await response.json();
      if (!card.isConnected || generation !== requestGeneration) return;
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
      if (generation === requestGeneration) schedule();
    }
  }

  timer = setTimeout(read, 0);
  return async install => {
    if (requestInFlight || state.firmware_uploading || !card.isConnected) return;
    ++requestGeneration;
    clearTimeout(timer);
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
      if (document.hidden) return;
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

window.espframeOfflineControls = function (container) {
  const path = "/espframe/api/v1/offline-photos";
  const section = document.createElement("div");
  container.append(section);

  const headers = {};
  let language;
  let strings = {};
  const translations = [];
  const text = (key, english, values = {}) => (strings[key] || english)
    .replace(/\{([a-z_]+)\}/g, (match, name) => values[name] ?? match);
  const bindText = (node, key, english) => {
    const update = () => { node.textContent = text(key, english); };
    translations.push(update);
    update();
  };

  const heading = document.createElement("h4");
  bindText(heading, "title", "Offline photos");
  const form = document.createElement("form");
  const field = (key, label, type, options) => {
    const row = document.createElement("label");
    row.className = "field";
    const control = document.createElement(options ? "select" : "input");
    if (options) {
      for (const [value, optionKey, name] of options) {
        const option = document.createElement("option");
        option.value = value;
        if (optionKey) bindText(option, optionKey, name);
        else option.textContent = name;
        control.append(option);
      }
    } else {
      control.type = type;
    }
    const caption = document.createTextNode("");
    bindText(caption, key, label);
    row.append(caption, control);
    form.append(row);
    return control;
  };
  const enabled = field("enable", "Enable offline caching", "checkbox");
  const source = field("source", "Offline photo source", "", [
    ["current", "current", "Current photo selection"], ["album", "album", "Selected album"],
  ]);
  const album = field("album_input", "Immich album link or ID", "text");
  album.autocomplete = "off";
  const updateAlbum = () => {
    album.parentElement.hidden = source.value !== "album";
    album.required = source.value === "album";
  };
  const storage = field("limit", "Cache limit", "", [
    ...[1, 2, 4, 8, 16].map((gib) => [gib, null, gib + " GiB"]),
    [0, "available", "Available space"],
  ]);
  const frequency = field("frequency", "Refresh frequency", "", [
    [0, "manual", "Manual"], [1, "hourly", "Hourly"], [2, "daily", "Daily"],
    [3, "weekly", "Weekly on Monday"], [4, "monthly", "Monthly on the 1st"],
  ]);
  const time = field("time", "Refresh time on the frame", "time");
  time.required = true;
  const preferScreenOff = field("sleep", "Prefer syncing while screen is off", "checkbox");
  const save = document.createElement("button");
  save.className = "btn";
  save.type = "submit";
  bindText(save, "save", "Save offline settings");
  save.disabled = true;
  form.append(save);

  const status = document.createElement("p");
  status.setAttribute("role", "status");
  const progress = document.createElement("progress");
  translations.push(() => progress.setAttribute("aria-label", text("progress", "Offline sync progress")));
  progress.setAttribute("aria-label", text("progress", "Offline sync progress"));
  const action = document.createElement("button");
  action.className = "btn";
  action.type = "button";
  const clear = document.createElement("button");
  clear.className = "btn";
  clear.type = "button";
  bindText(clear, "clear", "Clear offline cache");
  const formatCard = document.createElement("button");
  formatCard.className = "btn btn-danger";
  formatCard.type = "button";
  bindText(formatCard, "format", "Format SD card");
  const manage = document.createElement("details");
  const summary = document.createElement("summary");
  summary.style.cursor = "pointer";
  bindText(summary, "manage", "Manage card");
  const overview = document.createElement("div");
  const description = document.createElement("p");
  const bar = document.createElement("div");
  bar.style.cssText = "height:8px;border-radius:4px;margin:8px 0;";
  const usage = document.createElement("div");
  const fit = document.createElement("p");
  overview.append(description, bar, usage, fit);
  const cardButton = (key, label) => {
    const button = document.createElement("button");
    button.type = "button";
    button.className = "btn";
    bindText(button, key, label);
    return button;
  };
  const probe = cardButton("probe", "Check again");
  const test = cardButton("test", "Test SD card");
  const later = cardButton("later", "Sync while screen is off");
  const results = document.createElement("p");
  results.setAttribute("aria-live", "polite");
  manage.append(summary, probe, test, results, formatCard);
  let current;
  let waiting = false;
  let syncing = false;
  let formatting = false;
  let busy = false;
  let dirty = false;

  const number = (value, options) => value.toLocaleString(language, options);
  const formatSpace = (mib) => mib >= 1024
    ? number(mib / 1024, { maximumFractionDigits: 1 }) + " GiB"
    : number(mib, { maximumFractionDigits: 1 }) + " MiB";

  const updateCapacity = () => {
    const total = current.card_total_mib;
    const free = current.card_free_mib;
    const available = Math.max(0, free - 32 - Math.min(64, total / 16)) + (current.cached_mib || 0);
    const budget = Math.min(available, Number(storage.value) * 1024 || Infinity);
    const average = current.average_bytes || 256 * 1024;
    const count = Math.min(200000, Math.floor(budget * 1024 * 1024 / (average + 256)));
    fit.hidden = !total;
    fit.textContent = text("fit", "Estimated capacity") + " ≈ " + number(count) + " × " +
      number(Math.ceil(average / 1024)) + " KiB";
  };
  storage.addEventListener("change", updateCapacity);

  const showCard = (state) => {
    const labels = {
      unknown: text("checking", "Checking SD card…"),
      no_response: text("missing", "No response from the SD card. Check that it is inserted."),
      unformatted: text("unsupported", "Unsupported or damaged filesystem."),
      ready: text("ready", "Ready"),
      full: text("full", "SD card full"),
      changed: text("changed", "Card changed. Check again."),
      error: text("io_error", "SD card read or write error."),
    };
    const total = state.card_total_mib || 0;
    const used = Math.max(0, total - state.card_free_mib);
    const cached = Math.min(used, state.cached_mib || 0);
    const title = [state.card_model || "microSD", state.card_capacity_mib && formatSpace(state.card_capacity_mib),
      state.filesystem, labels[state.card_state]].filter(Boolean).join(" · ");
    description.textContent = title;
    bar.hidden = usage.hidden = !total;
    if (total) {
      const cachedEnd = 100 * cached / total;
      const usedEnd = 100 * used / total;
      bar.style.background = "linear-gradient(to right, #228c77 0% " + cachedEnd + "%, #8595ab " +
        cachedEnd + "% " + usedEnd + "%, #dbe3ea " + usedEnd + "% 100%)";
      usage.textContent = [text("cache", "Cached") + " " + formatSpace(cached),
        text("other", "Other") + " " + formatSpace(used - cached),
        text("free", "Free") + " " + formatSpace(state.card_free_mib)].join(" · ");
    }
    updateCapacity();
    const verified = state.read_kib_s && state.write_kib_s && !state.card_busy;
    results.hidden = !verified;
    if (verified) results.textContent = [text("verified", "Verified"),
      text("read", "Read") + " " + number(state.read_kib_s) + " KiB/s",
      text("write", "Write") + " " + number(state.write_kib_s) + " KiB/s"].join(" · ");
    probe.disabled = busy || formatting;
    test.disabled = busy || formatting || state.card_state !== "ready";
    formatCard.disabled = busy || formatting || !state.format_token;
    formatCard.hidden = !state.card_state;
    manage.hidden = overview.hidden = !state.card_state;
    if (state.card_state === "unknown" && !formatting && !busy) post("probe");
  };

  const refresh = watchAdminStatus(section, path, (state) => {
    if (state.language && state.language !== language) {
      language = state.language;
      strings = state.labels || {};
      if (state.labels) headers["X-Espframe-Offline-Labels"] = language;
      section.lang = language;
      section.dir = language === "he" ? "rtl" : "ltr";
      for (const update of translations) update();
    }
    if (!heading.isConnected) section.append(heading, overview, form, status, progress, action, later, clear, manage);
    if (!dirty) {
      enabled.checked = state.enabled;
      source.value = state.album_id ? "album" : "current";
      album.value = state.album_id || "";
      updateAlbum();
      storage.value = state.limit_gib;
      frequency.value = state.frequency;
      time.value = String(Math.floor(state.minute / 60)).padStart(2, "0") + ":" + String(state.minute % 60).padStart(2, "0");
      preferScreenOff.checked = state.prefer_screen_off;
    }
    current = state;
    syncing = state.syncing;
    waiting = state.waiting_screen;
    formatting = state.card_busy || state.format_status === "queued" || state.format_status === "formatting";
    showCard(state);
    progress.hidden = !syncing || formatting || waiting;
    if (syncing && state.estimated_photos > 0) {
      progress.max = state.estimated_photos;
      progress.value = Math.min(state.processed_photos || 0, progress.max);
    } else {
      progress.removeAttribute("value");
    }
    action.textContent = syncing || waiting ? text("cancel", "Cancel sync") : text("start", "Sync now");
    action.disabled = busy || formatting || !state.enabled || !state.source_selected || !state.card_mounted;
    later.hidden = !state.card_state || syncing || waiting;
    later.disabled = action.disabled;
    clear.disabled = action.disabled || (!state.cached_photos && state.card_state !== "full");
    save.disabled = busy || formatting || !dirty;
    const messages = [];
    if (formatting) {
      messages.push(state.card_action === "format" ? text("formatting", "Formatting the SD card…") :
        text("checking", "Checking SD card…"));
    } else if (!state.enabled) {
      messages.push(text("disabled", "Offline caching is off."));
    } else if (!state.source_selected) {
      messages.push(text("no_source", "Set up a photo source."));
    } else if (!state.card_mounted) {
      if (!state.card_state) messages.push(text("insert", "Insert a FAT32 microSD card."));
    } else if (waiting) {
      messages.push(text("waiting", "Waiting for the screen to turn off."));
    } else if (syncing) {
      if (state.resuming) messages.push(text("resume", "Resuming sync…"));
      messages.push(text("syncing", "Syncing. Downloaded: {downloaded}. Skipped: {skipped}.", {
        downloaded: number(state.downloaded_photos), skipped: number(state.skipped_photos || 0),
      }));
      if (state.eta_seconds > 0) messages.push(text("eta", "About {minutes} min remaining.", {
        minutes: number(Math.ceil(state.eta_seconds / 60)),
      }));
      if (state.estimated_download_kib > 0) {
        messages.push(text("estimate", "Estimated download: {size}.", {
          size: formatSpace(state.estimated_download_kib / 1024),
        }));
      }
    } else {
      if (state.playing_offline) messages.push(text("playing", "Playing offline."));
      messages.push(text("cached", "Cached photos: {count} · {size}", {
        count: number(state.cached_photos), size: formatSpace(state.cached_mib),
      }));
      if (state.last_sync_minute) {
        const date = new Date(state.last_sync_minute * 60000).toLocaleString(language, { timeZone: "UTC" });
        messages.push(text("last", "Last sync: {date} (frame time).", { date }));
      }
    }
    if (!state.card_state && state.enabled && state.card_mounted && state.card_total_mib > 0) {
      messages.push(text("space", "Card space: {free} free of {total}.", {
        free: formatSpace(state.card_free_mib), total: formatSpace(state.card_total_mib),
      }));
    }
    if (state.card_mounted && (syncing || waiting)) {
      messages.push(text("cached", "Cached photos: {count} · {size}", {
        count: number(state.cached_photos), size: formatSpace(state.cached_mib),
      }));
    }
    if (state.format_status === "complete") {
      messages.unshift(text("format_complete", "SD card formatted."));
    } else if (state.format_status === "failed") {
      messages.unshift(text("format_failed", "Could not format the SD card. Check that it is inserted and try again."));
    }
    status.textContent = messages.join(" ");
  }, 2000, () => {
    if (heading.isConnected) status.textContent = text("unavailable", "Offline cache status is unavailable.");
  }, headers);

  async function post(body) {
    busy = true;
    probe.disabled = true;
    test.disabled = true;
    later.disabled = true;
    action.disabled = true;
    clear.disabled = true;
    formatCard.disabled = true;
    save.disabled = true;
    try {
      const response = await fetch(path, { method: "POST", headers, body });
      if (!response.ok) throw new Error("Offline album request failed");
      return true;
    } catch (_) {
      status.textContent = text("failed", "Could not update offline photos.");
      return false;
    } finally {
      busy = false;
      refresh();
    }
  }

  form.addEventListener("input", () => {
    album.setCustomValidity("");
    updateAlbum();
    dirty = true;
    save.disabled = busy || formatting;
  });
  form.addEventListener("submit", async (event) => {
    event.preventDefault();
    if (busy || formatting || !form.reportValidity()) return;
    const [hours, minutes] = time.value.split(":").map(Number);
    let albumId = "";
    if (source.value === "album") {
      const entered = album.value.trim().toLowerCase();
      const match = entered.match(/(?:^|\/albums\/)([0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12})(?=$|[/?#])/);
      if (!match) {
        album.setCustomValidity(text("invalid_album", "Enter an Immich album link or ID."));
        album.reportValidity();
        return;
      }
      albumId = match[1];
    }
    if (await post(JSON.stringify({
      offline_cache_enabled: enabled.checked,
      offline_album_id: albumId,
      offline_cache_limit_gib: Number(storage.value),
      offline_sync_frequency: Number(frequency.value),
      offline_sync_minute: hours * 60 + minutes,
      offline_sync_screen_off: preferScreenOff.checked,
    }))) dirty = false;
  });
  probe.addEventListener("click", () => post("probe"));
  test.addEventListener("click", () => post("test"));
  later.addEventListener("click", () => post("screen_off"));
  action.addEventListener("click", () => { if (!busy && !formatting) post(syncing || waiting ? "cancel" : "sync"); });
  clear.addEventListener("click", () => {
    if (!busy && !formatting && window.confirm(text("confirm", "Remove the offline copies for this photo source from the SD card?"))) {
      post("clear");
    }
  });
  formatCard.addEventListener("click", () => {
    if (busy || formatting || !current?.format_token) return;
    const details = [description.textContent, usage.hidden ? "" : usage.textContent,
      text("format_confirm", "This erases every file on the SD card. Format it now?")];
    if (window.confirm(details.filter(Boolean).join("\n\n"))) post("format:" + current.format_token);
  });
};
