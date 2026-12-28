  var syncMemoryFilterUi = function () {};

  function hasConfiguredPhotoFilters() {
    return ["date_filter_enabled", "albums_enabled", "shared_albums_only", "people_enabled", "tags_enabled",
      "favorites_enabled", "rating_enabled", "location_enabled"].some(function (key) {
        return !!S[key];
      });
  }

  function makeMemoriesCard() {
    var body = el("div");
    var memoriesActive = S.photo_source === "Memories";
    var infoBanner = makeSettingInfoBanner("Using Memories disables any configured filters");
    var memoriesBadge = makeBadge(memoriesActive);
    var memoriesSecondaryFields = [];

    function setMemoriesSecondaryVisibility(visible) {
      infoBanner.style.display = visible ? "" : "none";
      memoriesSecondaryFields.forEach(function (secondaryField) {
        secondaryField.style.display = visible ? "" : "none";
      });
    }

    var memoriesToggle = toggleSettingRow({
      label: "Show Memories Only", value: memoriesActive,
      getValue: function () { return memoriesActive; },
      setValue: function (value) { memoriesActive = value; },
      onChange: function (value) {
        if (value) {
          S.photo_source = "Memories";
        } else {
          S.photo_source = hasConfiguredPhotoFilters() ? "Custom" : "All Photos";
        }
        setBadgeActive(memoriesBadge, value);
        setMemoriesSecondaryVisibility(value);
        syncMemoryFilterUi();
        saveSetting("photo_source", S.photo_source, { applyPhotoSource: true });
      }
    });
    body.appendChild(infoBanner);
    body.appendChild(memoriesToggle.field);

    if (S.memories_migration_notice) {
      var notice = el("div", "banner warning");
      notice.textContent = "Memories is available again as an exclusive On This Day source. Choose it from this panel to enable it. ";
      var dismiss = button("Dismiss", "btn btn-secondary", function () {
        post(endpoints.memories_migration_notice + "/turn_off").then(function () {
          S.memories_migration_notice = false;
          notice.style.display = "none";
        });
      });
      notice.appendChild(dismiss);
      body.appendChild(notice);
    }

    var memoriesWindowField = field("Memories Window");
    memoriesWindowField.appendChild(selectFromOptions(
      productSettingOptions("memories_window"),
      S.memories_window,
      function (value) {
        S.memories_window = value;
        saveSetting("memories_window", value, { applyPhotoSource: true });
      },
      function (value) {
        if (value === "Within 1 Day") return "±1 Day";
        if (value === "Within 2 Days") return "±2 Days";
        if (value === "Within 3 Days") return "±3 Days";
        if (value === "Within 7 Days") return "±7 Days";
        return value;
      }
    ));
    body.appendChild(memoriesWindowField);
    memoriesSecondaryFields.push(memoriesWindowField);

    var memoriesFallbackRow = toggleSettingRow({
      label: "Fallback to All Photos", value: !!S.memories_fallback,
      getValue: function () { return !!S.memories_fallback; },
      setValue: function (value) { S.memories_fallback = value; },
      onChange: function (value) {
        S.memories_fallback = value;
        saveSetting("memories_fallback", value, { applyPhotoSource: true });
      }
    });
    body.appendChild(memoriesFallbackRow.field);
    memoriesSecondaryFields.push(memoriesFallbackRow.field);
    setMemoriesSecondaryVisibility(memoriesActive);

    return makeCollapsibleCard("Memories", body, true, memoriesBadge);
  }

  function makeConnectionCard() {
    // Connection
    var connBody = el("div");
    var connStatus = el("div", "status mb-12");
    connStatus.id = "conn-status";

    function showSaved(msg) {
      setStatus(connStatus, msg || "Saved", "green", 3000);
    }

    function showConnectionError(msg) {
      setStatus(connStatus, msg, "red");
    }

    var urlField = makeConnectionUrlField(S.immich_url);
    var urlInput = urlField.input;
    urlInput.onchange = function () {
      var normalized = normalizeConnectionUrl(urlInput.value);
      saveAndVerifyConnectionUrl(normalized).then(function () {
        if (S.immich_url === normalized) urlInput.value = normalized;
        showSaved("URL saved");
      }).catch(function () {
        showConnectionError("Failed to save URL");
      });
    };
    connBody.appendChild(urlField.field);

    var f2 = field("API Key");
    if (highlightApiKeyAfterRestore) f2.classList.add("api-key-restore-required");
    var keyConfigured = S.api_key_configured;
    var keyWrap = el("div");

    function showKeyMasked() {
      keyWrap.replaceChildren();
      keyWrap.appendChild(makeMaskedApiKeyRow(function () {
        keyWrap.replaceChildren();
        keyWrap.appendChild(makeKeyInput());
        connectFieldLabels(f2);
      }));
    }

    function makeKeyInput() {
      var keyControl = makeApiKeyInputGroup({
        type: "text",
        value: "",
        placeholder: "Paste your Immich API key",
        buttonText: "Save",
        buttonClass: "btn btn-primary",
        onButtonClick: function (keyInput, saveBtn) {
          var v = keyInput.value.trim();
          if (!v) return;
          saveBtn.disabled = true;
          saveBtn.textContent = "Saving\u2026";
          saveAndVerifyApiKey(v).then(function () {
            var wasHighlighted = highlightApiKeyAfterRestore;
            highlightApiKeyAfterRestore = false;
            f2.classList.remove("api-key-restore-required");
            if (wasHighlighted) showBanner("Immich API key saved.", "success");
            showSaved("API key saved");
            showKeyMasked();
          }).catch(function () {
            saveBtn.disabled = false;
            saveBtn.textContent = "Save";
            showConnectionError("Failed to save API key");
          });
        }
      });
      return keyControl.group;
    }

    if (keyConfigured) {
      showKeyMasked();
    } else {
      keyWrap.appendChild(makeKeyInput());
    }

    f2.appendChild(keyWrap);
    connBody.appendChild(f2);

    connBody.appendChild(productSelectSettingField("Connection Timeout", "conn_timeout"));

    connBody.appendChild(connStatus);
    nativeAdminOnly: if (nativeAdmin && window["espframeWatchImmich"]) {
      var badges = el("div", "card-header-right");
      badges.style.flexWrap = "wrap";
      badges.style.justifyContent = "flex-end";
      var immichBadge = makeConnectionHeaderBadge("immich-connection-badge");
      var wireguardBadge = makeConnectionHeaderBadge("wireguard-connection-badge");
      var tailscaleBadge = makeConnectionHeaderBadge("tailscale-connection-badge");
      badges.append(immichBadge, wireguardBadge, tailscaleBadge);
      var connectionCard = makeCollapsibleCard("Connection", connBody, true, badges);
      if (S.wireguard_available) {
        connBody.appendChild(makeWireguardSettings({
          card: connectionCard, wireguard: wireguardBadge, tailscale: tailscaleBadge
        }));
      }
      window["espframeWatchImmich"](connectionCard, function (state) {
        var result = state && !state.restarting ? state.immich : "";
        var known = ["responding", "waiting_for_network", "rejected", "unreachable", "request_failed"].includes(result);
        updateConnectionBadge(immichBadge, known, result === "responding", "Immich", "Unable to connect");
      });
      return connectionCard;
    }
    if (S.wireguard_available) connBody.appendChild(makeWireguardSettings());
    return makeCollapsibleCard("Connection", connBody, true);

  }

  function saveAndVerifyWireguardPrivateKey(value) {
    var privateKey = String(value || "").trim();
    var configured = !!privateKey;
    // The key is write-only. Only whether it is set enters browser state.
    return settingSaves.save({ wireguard_private_key_configured: configured }, function () {
      return apiClient.updateSettings(
        { wireguard_private_key: privateKey },
        [legacySettingWrite("wireguard_private_key", privateKey)]
      )
        .then(function () { return delayMs(150); })
        .then(function () { return getConfigurationSnapshot(); })
        .then(function (snapshot) {
          if (!snapshot.secrets_configured || !!snapshot.secrets_configured.wireguard_private_key !== configured) {
            throw Error("verify_failed");
          }
        });
    });
  }

  // Read-only tunnel state. Hidden until the firmware reports its status
  // sensors, so older builds and builds without them show nothing.
  // Sensor states arrive as raw strings ("true"/"ON") and are absent until reported.
  function wireguardSensorOn(value) {
    return value === true || value === "true" || value === "ON";
  }

  function updateConnectionBadge(badge, enabled, connected, connectedText = "Connected", disconnectedText = "Disconnected") {
    badge.style.display = enabled ? "" : "none";
    badge.classList.toggle("disconnected", !connected);
    var message = connected ? connectedText : disconnectedText;
    if (enabled && badge.textContent.trim() !== message)
      setStatus(badge, message, connected ? "green" : "");
  }

  function makeConnectionHeaderBadge(id: string) {
    var badge = el("span", "disclosure-badge");
    badge.id = id;
    badge.style.display = "none";
    return badge;
  }

  function updateVpnHeaderBadge(badge: HTMLElement, name: string, enabled: boolean, connected: boolean) {
    updateConnectionBadge(badge, enabled, connected, name, name);
    badge.title = name + (connected ? " connected" : " disconnected");
  }

  function updateWireguardStatus(statusEl, headerBadge?: HTMLElement) {
    if (!statusEl) return;
    var running = wireguardSensorOn(S.wireguard_tunnel_enabled);
    var connected = running && wireguardSensorOn(S.wireguard_connected);
    var age = running ? formatWireguardHandshakeAge(S.wireguard_handshake_age) : "";
    statusEl.title = age ? "Last handshake " + age : "";
    updateConnectionBadge(statusEl, !!S.wireguard_enabled, connected);
    nativeAdminOnly: if (headerBadge) updateVpnHeaderBadge(headerBadge, "WireGuard", !!S.wireguard_enabled, connected);
  }

  function updateWireguardStatusFromPage() {
    updateWireguardStatus(document.getElementById("wireguard-status"));
  }

  function makeWireguardSettings(header?: { card: HTMLElement; wireguard: HTMLElement; tailscale: HTMLElement }) {
    var body = el("div", "wireguard");
    var tunnelStatus = el("div", "disclosure-badge");
    tunnelStatus.id = "wireguard-status";
    updateWireguardStatus(tunnelStatus, header?.wireguard);
    var status = el("div", "status mb-12");
    var restartNotice = el("div", "reset-backup-notice mb-12");
    showRestart(false);
    var restartRequired;
    var refreshWireguardStatus;
    var tailscale;
    var restartText = el("span");
    restartText.textContent = "WireGuard changes apply after the frame restarts.";
    var restartButton = button("Restart now", "btn btn-primary btn-sm", function () {
      restartButton.disabled = true;
      restartButton.textContent = "Restarting...";
      rebootFrame().then(() => showRestart(false), () => {})
        .finally(function () {
          setTimeout(function () {
            restartButton.disabled = false;
            restartButton.textContent = "Restart now";
          }, 3000);
        });
    });
    restartNotice.appendChild(restartText);
    restartNotice.appendChild(restartButton);

    function showRestart(pending) {
      restartNotice.style.display = pending ? "" : "none";
    }
    function saved() {
      setStatus(status, "");
      if (restartRequired === undefined) showRestart(true);
    }
    function saveWireguardSetting(key, value) {
      if (String(value) === String(S[key] ?? "")) return;
      saveSetting(key, value).then(() => saved(), () => {});
    }
    function failed(message) {
      setStatus(status, message, "red");
    }

    var detailsBody = el("div");
    var panel = makeInlineDisclosure("Wireguard Vpn Settings", detailsBody, false);
    var wireguardToggle = {
      label: "Connect through WireGuard",
      disabled: false,
      value: !!S.wireguard_enabled,
      getValue: function () { return !!S.wireguard_enabled; },
      setValue: function (value) { S.wireguard_enabled = value; },
      details: panel,
      onChange: function () {
        updateWireguardStatus(tunnelStatus, header?.wireguard);
        nativeAdminOnly: if (viaWireguard && !S.wireguard_enabled) {
          // A lost reply is inconclusive when this write removes our own route.
          saveSettingValues({ wireguard_enabled: false }).then(function () {
            saved();
            showBanner("WireGuard is off. Reconnect to Settings over Wi-Fi.", "info", 0);
          }, function (error) {
            if (error instanceof EspframeApiError && (error.kind === "offline" || error.kind === "timeout" ||
                (error.status === 200 && error.message === "invalid_server_response"))) {
              showBanner("No confirmation received. Check WireGuard in Settings over Wi-Fi.", "info", 0);
              renderSettingsAfterEditing();
              return;
            }
            reportSettingSaveFailure();
          });
          return;
        }
        saveSetting("wireguard_enabled", !!S.wireguard_enabled).then(function () {
          saved();
          nativeAdminOnly: if (refreshWireguardStatus) refreshWireguardStatus();
          nativeAdminOnly: if (tailscale) tailscale.refresh();
        }, () => updateWireguardStatus(tunnelStatus, header?.wireguard));
      }
    };
    var enabled = toggleSettingRow(wireguardToggle);
    panel.style.display = S.wireguard_enabled ? "" : "none";
    var controls = el("div", "inline-disclosure-right");
    enabled.toggle.replaceWith(controls);
    controls.append(tunnelStatus, enabled.toggle);
    body.appendChild(enabled.field);

    // An empty value clears the setting; anything else must pass isValid and is
    // saved in its canonical form.
    function textField(label, key, placeholder, hint, maxLength, isValid, invalidMessage, canonical?) {
      var f = field(label);
      var inputEl = input("text", S[key], placeholder, maxLength);
      var error = makeFieldError();
      inputEl.onchange = function () {
        var raw = inputEl.value.trim();
        if (raw && !isValid(raw)) {
          error.textContent = invalidMessage;
          return;
        }
        var value = raw && canonical ? canonical(raw) : raw;
        error.textContent = "";
        inputEl.value = value;
        saveWireguardSetting(key, value);
      };
      f.appendChild(inputEl);
      f.appendChild(error);
      if (hint) {
        var hintEl = el("div", "field-hint");
        hintEl.textContent = hint;
        f.appendChild(hintEl);
      }
      return f;
    }

    detailsBody.appendChild(textField(
      "Server Address", "wireguard_endpoint", "vpn.example.com",
      "Public IP address or hostname of your WireGuard server, such as your router.",
      253, isValidWireguardEndpoint, "Enter a hostname or IPv4 address without http:// or a port."
    ));

    var portField = field("Server Port");
    var portInput = input("text", S.wireguard_port, "51820", 5);
    portInput.inputMode = "numeric";
    var portError = makeFieldError();
    portInput.onchange = function () {
      var value = portInput.value.trim();
      if (!isValidWireguardPort(value)) {
        portError.textContent = "Enter a port from 1 to 65535.";
        return;
      }
      portError.textContent = "";
      saveWireguardSetting("wireguard_port", Number(value));
    };
    portField.appendChild(portInput);
    portField.appendChild(portError);
    detailsBody.appendChild(portField);

    detailsBody.appendChild(textField(
      "Frame Address", "wireguard_address", "192.168.88.200",
      "The address this frame has inside the VPN. Use the address assigned to this peer on your WireGuard server.",
      15, isValidWireguardAddress, "Enter an IPv4 address such as 192.168.88.200."
    ));
    detailsBody.appendChild(textField(
      "Network Mask", "wireguard_netmask", "255.255.255.0",
      "The subnet mask for the frame’s VPN address. Add remote networks under Allowed IPs.",
      15, isValidIpv4Netmask, "Enter a netmask such as 255.255.255.0."
    ));
    detailsBody.appendChild(textField(
      "Allowed IPs", "wireguard_allowed_ips", "192.168.88.0/24",
      "Up to 4 networks to route through the VPN, separated by commas. Directly connected Wi-Fi networks take priority.",
      100,
      function (value) { return !!normalizeWireguardAllowedIps(value); },
      "Enter up to 4 networks such as 192.168.88.0/24.",
      normalizeWireguardAllowedIps
    ));
    if (S.wireguard_dns_servers !== undefined) {
      detailsBody.appendChild(textField(
        "DNS Servers", "wireguard_dns_servers", "192.168.88.2, 192.168.88.3",
        "Overrides Wi-Fi DNS for the whole frame while connected. Include the DNS and Immich addresses in Allowed IPs. Leave blank to use Wi-Fi DNS.",
        64, normalizeWireguardDnsServers, "Enter one or two different IPv4 addresses separated by a comma.",
        normalizeWireguardDnsServers
      ));
    }
    detailsBody.appendChild(textField(
      "Server Public Key", "wireguard_peer_public_key", "",
      "The public key of the WireGuard interface on your server.",
      44, isValidWireguardKey, "Enter a 44-character WireGuard key."
    ));

    var keyField = field("Frame Private Key");
    var keyWrap = el("div");
    var keyError = makeFieldError();
    function showKeyMasked() {
      keyWrap.replaceChildren();
      var row = makeMaskedApiKeyRow(function () {
        keyWrap.replaceChildren();
        keyWrap.appendChild(makeKeyInput());
        connectFieldLabels(keyField);
      });
      row.appendChild(button("Remove", "btn btn-secondary", function () {
        saveAndVerifyWireguardPrivateKey("").then(function () {
          saved();
          showKeyInput();
        }, function () {
          failed("Failed to remove private key");
        });
      }));
      keyWrap.appendChild(row);
    }
    function showKeyInput() {
      keyWrap.replaceChildren();
      keyWrap.appendChild(makeKeyInput());
      connectFieldLabels(keyField);
    }
    function makeKeyInput() {
      return makeApiKeyInputGroup({
        type: "password",
        value: "",
        placeholder: "Paste the frame's private key",
        buttonText: "Save",
        buttonClass: "btn btn-primary",
        onButtonClick: function (keyInput, saveBtn) {
          var value = keyInput.value.trim();
          if (!isValidWireguardKey(value)) {
            keyError.textContent = "Enter a 44-character WireGuard key.";
            return;
          }
          keyError.textContent = "";
          saveBtn.disabled = true;
          saveBtn.textContent = "Saving\u2026";
          saveAndVerifyWireguardPrivateKey(value).then(function () {
            saved();
            showKeyMasked();
          }, function () {
            saveBtn.disabled = false;
            saveBtn.textContent = "Save";
            failed("Failed to save private key");
          });
        }
      }).group;
    }
    if (S.wireguard_private_key_configured) showKeyMasked();
    else showKeyInput();
    keyField.appendChild(keyWrap);
    keyField.appendChild(keyError);
    var keyHint = el("div", "field-hint");
    keyHint.textContent = "Stored on the frame and never shown again. It is not included in settings backups.";
    keyField.appendChild(keyHint);
    detailsBody.appendChild(keyField);

    body.append(panel, status, restartNotice);
    nativeAdminOnly: if (nativeAdmin) {
      // The saved address can differ from the active tunnel until restart.
      var viaWireguard = location.hostname === S.wireguard_address;
      enabled.toggle.addEventListener("click", function (event) {
        if (viaWireguard && S.wireguard_enabled &&
            !window.confirm("Turn off WireGuard? This will disconnect you from Settings. You’ll need access to the frame’s local Wi-Fi network to reconnect."))
          event.stopImmediatePropagation();
      }, true);
      refreshWireguardStatus = window["espframeWatchWireguard"](header?.card || body, function (state) {
        if (typeof state.via_wireguard === "boolean") viaWireguard = state.via_wireguard;
        restartRequired = state.restart_required;
        if (restartRequired !== undefined) showRestart(restartRequired);
        var runningChanged = S.wireguard_tunnel_enabled !== state.running;
        S.wireguard_connected = state.connected;
        S.wireguard_tunnel_enabled = state.running;
        S.wireguard_handshake_age = state.handshake_age;
        updateWireguardStatus(tunnelStatus, header?.wireguard);
        if (runningChanged && tailscale) tailscale.refresh();
      });
      if (window["espframeTailscaleSettings"]) {
        var lockHint = el("div", "field-hint");
        lockHint.hidden = true;
        lockHint.textContent = "Turn off Tailscale to use WireGuard.";
        enabled.field.appendChild(lockHint);
        tailscale = window["espframeTailscaleSettings"]({
          el, makeInlineDisclosure, setStatus, toggleSettingRow, updateConnectionBadge,
          card: header?.card,
          updateHeaderBadge: function (enabled, connected) {
            if (header) updateVpnHeaderBadge(header.tailscale, "Tailscale", enabled, connected);
          },
          wireguardSelected: function () { return !!S.wireguard_enabled || wireguardSensorOn(S.wireguard_tunnel_enabled); },
          lockWireguard: function (locked, checking) {
            wireguardToggle.disabled = locked && !S.wireguard_enabled;
            enabled.toggle.tabIndex = wireguardToggle.disabled ? -1 : 0;
            enabled.toggle.style.opacity = wireguardToggle.disabled ? ".35" : "";
            enabled.toggle.style.cursor = wireguardToggle.disabled ? "not-allowed" : "";
            enabled.toggle.setAttribute("aria-disabled", String(wireguardToggle.disabled));
            lockHint.hidden = checking || !wireguardToggle.disabled;
          }
        });
        var settings = document.createDocumentFragment();
        settings.append(body, tailscale.element);
        return settings;
      }
    }
    return body;
  }

  function makeFrequencyCard() {
    var dispBody = el("div");
    nativeAdminOnly: if (nativeAdmin) {
      dispBody.appendChild(nativeDurationSettingField("Slideshow Interval", productSettingOptions("interval"), S.interval,
        nativeIntervalSeconds, String, 2, 86400, function (seconds) {
          saveSetting("interval", nativeIntervalLabel(seconds));
        }));
    }
    if (!nativeAdmin) dispBody.appendChild(productSelectSettingField("Slideshow Interval", "interval"));
    if (hasWritableSetting("slideshow_progress_ring_enabled")) {
      dispBody.appendChild(toggleSettingRow({
        label: "Slideshow Progress Ring",
        value: S.slideshow_progress_ring_enabled,
        getValue: function () { return S.slideshow_progress_ring_enabled; },
        setValue: function (value) { S.slideshow_progress_ring_enabled = value; },
        onChange: function (value) { saveSetting("slideshow_progress_ring_enabled", value); }
      }).field);
    }
    return makeCollapsibleCard("Frequency", dispBody, true);

  }

  type ImmichAlbumOption = { id: string; name: string };

  function makeImmichAlbumPicker(actionLabel: string, choose: (album: ImmichAlbumOption) => string) {
    var picker = el("div", "field");
    var searchField = field("Search albums by name");
    var search = input("search", "", "Search albums", 255) as HTMLInputElement;
    searchField.appendChild(search);
    var resultsField = field("Matching albums");
    var results = el("select", "select");
    resultsField.appendChild(results);
    var status = el("div", "status");
    status.setAttribute("role", "status");
    var controls = el("div");
    controls.hidden = true;
    var loading = false;
    var albums = new Map<string, ImmichAlbumOption>();
    var duplicateNames = new Set<string>();
    var selectAlbum = button(actionLabel, "btn btn-secondary btn-sm", function () {
      var album = albums.get(results.value);
      if (!album) return;
      var error = choose(album);
      setStatus(status, error || "Selected " + album.name + ".", error ? "red" : "green");
    });
    var browse = button("Browse Immich albums", "btn btn-secondary btn-sm", async function () {
      if (loading) return;
      loading = true;
      setStatus(status, "Loading Immich albums…");
      try {
        var payload = await apiClient.getImmichAlbums();
        if (!Array.isArray(payload)) throw new Error("Invalid album list");
        albums.clear();
        duplicateNames.clear();
        var names = new Set<string>();
        payload.forEach(function (album) {
          if (!album || typeof album.name !== "string" || typeof album.id !== "string") return;
          var id = normalizeImmichAlbumId(album.id);
          if (!id || id !== album.id.toLowerCase() || albums.has(id)) return;
          var name = album.name.trim() || "Untitled album";
          if (names.has(name)) duplicateNames.add(name);
          names.add(name);
          albums.set(id, { id, name });
        });
        albums = new Map(Array.from(albums).sort(function (a, b) { return a[1].name.localeCompare(b[1].name); }));
        controls.hidden = albums.size === 0;
        if (albums.size) {
          browse.hidden = true;
          search.value = "";
          updateResults();
          if (!search.disabled) search.focus();
        } else {
          setStatus(status, "No albums are available to this Immich account.");
        }
      } catch (error) {
        var code = error instanceof EspframeApiError ? error.status : 0;
        var message = code === 403 ? "Check that the Immich API key has album.read permission." :
          code === 409 ? "Save the Immich server URL and API key before browsing albums." :
          code === 413 ? "The album list is too large for the frame. Enter the album ID manually." :
          code === 404 || code === 405 ? "Album browsing needs newer firmware. Enter the album ID manually." :
          "Could not load Immich albums. Try again or enter the album ID manually.";
        setStatus(status, message, "red");
      } finally {
        loading = false;
      }
    });

    function updateResults() {
      var query = search.value.trim().toLocaleLowerCase();
      var items = document.createDocumentFragment();
      var count = 0;
      var previous = results.value;
      albums.forEach(function (album) {
        if (album.name.toLocaleLowerCase().indexOf(query) < 0) return;
        var option = el("option");
        option.value = album.id;
        option.textContent = duplicateNames.has(album.name) ? album.name + " (" + album.id.slice(-8) + ")" : album.name;
        items.appendChild(option);
        count++;
      });
      results.replaceChildren(items);
      if (previous && Array.from(results.options).some(function (option) { return option.value === previous; })) {
        results.value = previous;
      }
      selectAlbum.hidden = !count;
      setStatus(status, count ? "" : "No albums match your search.");
    }
    search.oninput = updateResults;
    search.onkeydown = function (event) { if (event.key === "Enter") event.preventDefault(); };
    controls.append(searchField, resultsField, selectAlbum);
    picker.append(browse, controls, status);
    return picker;
  }

  function makeNativePhotoSourcePanel() {
    var labels = { all: "All photos", favorites: "Favourites", album: "Album", memories: "On This Day", custom: "Custom filters" };
    var form = el("form");
    var sourceField = field("Photo source");
    var source = selectFromOptions(Object.keys(labels), S.photo_source_mode, syncAlbum,
      function (value) { return labels[value]; });
    sourceField.appendChild(source);
    var albumField = field("Immich album link or ID");
    var album = input("text", S.album_id, "Paste album link or UUID", 512);
    var albumHint = el("div", "setting-hint");
    albumHint.textContent = "The Immich API key needs album.read permission.";
    albumField.append(album, albumHint, makeImmichAlbumPicker("Use album", function (selected) {
      album.value = selected.id;
      album.setCustomValidity("");
      return "";
    }));
    var apply = button("Save photo source", "btn btn-secondary btn-sm") as HTMLButtonElement;
    apply.type = "submit";
    var status = el("div", "status");
    status.setAttribute("role", "status");
    form.append(sourceField, albumField, apply, status);

    function syncAlbum() {
      albumField.hidden = source.value !== "album";
      album.disabled = albumField.hidden;
      album.required = !albumField.hidden;
      album.setCustomValidity("");
    }
    album.oninput = function () { album.setCustomValidity(""); };
    syncAlbum();

    form.onsubmit = async function (event) {
      event.preventDefault();
      if (apply.disabled) return;
      var values: ConfigurationValues = { photo_source_mode: source.value };
      if (source.value === "album") {
        var albumId = normalizeImmichAlbumId(album.value.trim());
        if (!albumId || !isValidUuidList(albumId) || albumId.includes(",")) {
          album.setCustomValidity("Enter one Immich album link or ID.");
          album.reportValidity();
          return;
        }
        values.album_id = albumId;
      }
      source.disabled = album.disabled = apply.disabled = true;
      setStatus(status, "");
      try {
        await saveSettingValues(values);
        showBanner("Photo source saved.", "success");
      } catch (_) {
        setStatus(status, "Could not save the photo source.", "red");
      } finally {
        source.disabled = apply.disabled = false;
        syncAlbum();
      }
    };
    return makeInlineDisclosure("Photo source presets", form, false);
  }

  function makeFiltersCard() {
    var body = el("div");
    var memoriesActive = S.photo_source === "Memories";
    var filterCard: HTMLElement;
    function filtersActive() {
      return !memoriesActive && hasConfiguredPhotoFilters();
    }
    var filterBadge = makeBadge(filtersActive());
    function updateFilterBadge() {
      filterBadge.textContent = memoriesActive ? "Disabled" : "On";
      filterBadge.className = "on-badge" + (filtersActive() || memoriesActive ? " active" : "");
    }
    var [major, minor] = String(S.immich_server_version || "").split(".").map(Number);
    var supportsStructured = S.immich_filter_support === "structured" ||
      (isFinite(major) && isFinite(minor) && (major > 3 || (major === 3 && minor >= 2)));
    var compatibilityUpdates = [];
    function updateCompatibility() {
      compatibilityUpdates.forEach(function (update) { update(); });
    }

    function applySetting(key, value) {
      updateFilterBadge();
      updateCompatibility();
      return saveSetting(key, value, { applyPhotoSource: true });
    }
    function updateMemoryFilterLock() {
      var toggles = body.querySelectorAll('[role="switch"]');
      Array.prototype.forEach.call(toggles, function (toggleEl) {
        var toggle = toggleEl as HTMLElement & {
          __memoryOriginalOnclick?: any; __memoryOriginalOnkeydown?: any;
          __memoryOriginalAriaDisabled?: string | null; __memoryOriginalTabindex?: string | null;
          __memoryOriginalOpacity?: string; __memoryOriginalCursor?: string; __memoryLocked?: boolean;
        };
        if (memoriesActive && !toggle.__memoryLocked) {
          toggle.__memoryOriginalOnclick = toggle.onclick;
          toggle.__memoryOriginalOnkeydown = toggle.onkeydown;
          toggle.__memoryOriginalAriaDisabled = toggle.getAttribute("aria-disabled");
          toggle.__memoryOriginalTabindex = toggle.getAttribute("tabindex");
          toggle.__memoryOriginalOpacity = toggle.style.opacity;
          toggle.__memoryOriginalCursor = toggle.style.cursor;
          toggle.__memoryLocked = true;
        }
        if (memoriesActive) {
          toggle.setAttribute("aria-disabled", "true");
          toggle.setAttribute("tabindex", "-1");
          toggle.style.opacity = ".35";
          toggle.style.cursor = "not-allowed";
          toggle.onclick = function () {};
          toggle.onkeydown = function (event) { event.preventDefault(); };
        } else if (toggle.__memoryLocked) {
          if (toggle.__memoryOriginalAriaDisabled == null) toggle.removeAttribute("aria-disabled");
          else toggle.setAttribute("aria-disabled", toggle.__memoryOriginalAriaDisabled);
          if (toggle.__memoryOriginalTabindex == null) toggle.removeAttribute("tabindex");
          else toggle.setAttribute("tabindex", toggle.__memoryOriginalTabindex);
          toggle.style.opacity = toggle.__memoryOriginalOpacity || "";
          toggle.style.cursor = toggle.__memoryOriginalCursor || "";
          toggle.onclick = toggle.__memoryOriginalOnclick;
          toggle.onkeydown = toggle.__memoryOriginalOnkeydown;
          delete toggle.__memoryLocked;
        }
      });
      var controls = body.querySelectorAll("select, input, button");
      Array.prototype.forEach.call(controls, function (controlEl) {
        var control = controlEl as HTMLSelectElement & { __memoryOriginalDisabled?: boolean; __memoryLocked?: boolean };
        if (control.closest(".banner")) return;
        if (memoriesActive && !control.__memoryLocked) {
          control.__memoryOriginalDisabled = control.disabled;
          control.__memoryLocked = true;
        }
        if (memoriesActive) control.disabled = true;
        else if (control.__memoryLocked) {
          control.disabled = !!control.__memoryOriginalDisabled;
          delete control.__memoryLocked;
        }
      });
      if (filtersInfoBanner) filtersInfoBanner.style.display = memoriesActive ? "" : "none";
      nativeAdminOnly: if (photoOrder) photoOrder.hidden = memoriesActive;
      if (filterCard) filterCard.classList.toggle("memory-filter-disabled", memoriesActive);
      updateFilterBadge();
    }

    var filtersInfoBanner = makeSettingInfoBanner("Using Memories disables any configured filters");
    filtersInfoBanner.style.display = memoriesActive ? "" : "none";
    body.appendChild(filtersInfoBanner);
    nativeAdminOnly: if (nativeSettings.has("photo_order")) {
      var photoOrder = field("Photo Order");
      var photoOrderKey = "photo_order";
      var photoOrderSelect = selectFromOptions(["Random", "Cycle through all photos"], S[photoOrderKey], function (value) {
        saveSetting(photoOrderKey, value);
        updateCompatibility();
      });
      photoOrder.appendChild(photoOrderSelect);
      var photoOrderHint = el("div", "setting-hint");
      photoOrderHint.textContent = "Photos play from newest to oldest. Restarting the frame or changing the source or filters starts a new cycle.";
      photoOrder.appendChild(photoOrderHint);
      body.appendChild(photoOrder);
    }
    appendDateFilterControls(body, updateFilterBadge);
    function addSelect(label, key, disabled, reason, recoveryValue?) {
      var f = field(label);
      var control = selectFromOptions(productSettingOptions(key), S[key], function (value) {
        S[key] = value;
        applySetting(key, value);
      });
      if (disabled && recoveryValue != null) {
        Array.prototype.forEach.call(control.options, function (optionEl) {
          optionEl.disabled = String(optionEl.value) !== String(recoveryValue);
        });
      }
      f.appendChild(control);
      if (disabled && reason) {
        var hint = el("div", "setting-hint");
        hint.textContent = reason;
        f.appendChild(hint);
      }
      body.appendChild(f);
      return f;
    }
    function saveList(editor, idKey, labelKey) {
      var ids = editor.getIdsValue();
      var labels = editor.getLabelsValue();
      editor.error.textContent = "";
      if (photoIdFieldTooLong(ids) || photoLabelFieldTooLong(labels)) {
        editor.error.textContent = "List exceeds the 255-character device limit.";
        return;
      }
      if (ids && !isValidUuidList(ids)) {
        editor.error.textContent = "Invalid UUID format";
        return;
      }
      saveSettingValues({ [idKey]: ids, [labelKey]: labels }).then(applyPhotoSource).catch(reportSettingSaveFailure);
      updateCompatibility();
    }
    function addExclusions(parent, label, idKey, labelKey, noun) {
      var nested = document.createElement("details");
      nested.className = "filter-nested filter-exclusions";
      nested.open = !!String(S[idKey] || "").trim();
      var summary = document.createElement("summary");
      summary.textContent = label;
      nested.appendChild(summary);
      var timer = null;
      var editor = photoIdListField({
        label: "", idKey: idKey, labelKey: labelKey,
        idPlaceholder: "Paste excluded " + noun + " UUID", labelPlaceholder: "Optional label",
        addText: "Exclude " + noun, removeTitle: "Remove exclusion",
        moveUpTitle: "Move up", moveDownTitle: "Move down",
        disableEditing: !supportsStructured, allowClearLast: !supportsStructured,
        idChanges: {}, labelChanges: {}, clearChanges: {}, reorderChanges: {},
        onChange: function (_changes, delayMs) {
          clearTimeout(timer);
          timer = setTimeout(function () { saveList(editor, idKey, labelKey); }, delayMs == null ? 600 : delayMs);
        }
      });
      if (noun === "album" && supportsStructured) {
        nested.appendChild(makeImmichAlbumPicker("Exclude album", editor.addSelectedAlbum));
      }
      nested.appendChild(editor.field);
      if (!supportsStructured) {
        var hint = el("div", "setting-hint compatibility-disabled");
        hint.textContent = "Requires Immich server version 3.2 or newer. Saved exclusions can be removed.";
        nested.appendChild(hint);
      }
      parent.appendChild(nested);
    }

    function addGroup(label, enabledKey, idKey, labelKey, noun, options) {
      var details = el("div", "filter-group-details filter-lists");
      var canUseSharedAlbums = options.sharedAlbumsOnly && hasWritableSetting("shared_albums_only");
      var row = toggleSettingRow({
        label: "Filter by " + label, value: !!S[enabledKey],
        getValue: function () { return !!S[enabledKey]; },
        setValue: function (value) { S[enabledKey] = value; }, details: details,
        onChange: function (value) { applySetting(enabledKey, value); }
      });
      var toggleClick = row.toggle.onclick;
      var compatibilityHint = el("div", "setting-hint compatibility-disabled");
      compatibilityHint.textContent = "Saved exclusions require Immich 3.2 or newer. Remove them below before enabling this group.";
      row.field.appendChild(compatibilityHint);
      function updateGroupCompatibility() {
        var hasUnsupportedExclusions = !supportsStructured && !!String(S[options.excludedIdKey] || "").trim();
        var blocked = hasUnsupportedExclusions && !S[enabledKey];
        row.toggle.onclick = blocked ? function () {} : toggleClick;
        row.toggle.setAttribute("aria-disabled", blocked ? "true" : "false");
        row.toggle.setAttribute("tabindex", blocked ? "-1" : "0");
        row.toggle.style.opacity = blocked ? ".35" : "";
        compatibilityHint.style.display = blocked ? "" : "none";
        details.style.display = S[enabledKey] || hasUnsupportedExclusions ||
          (canUseSharedAlbums && S.shared_albums_only) ? "" : "none";
      }
      compatibilityUpdates.push(updateGroupCompatibility);
      body.appendChild(row.field);
      var sharedAlbumsHint: HTMLElement = null;
      if (canUseSharedAlbums) {
        var sharedRow = toggleSettingRow({
          label: "Shared Albums Only", value: !!S.shared_albums_only,
          getValue: function () { return !!S.shared_albums_only; },
          setValue: function (value) { S.shared_albums_only = value; },
          onChange: function (value) {
            applySetting("shared_albums_only", value);
            updateGroupCompatibility();
            updateSharedAlbumsUi();
          }
        });
        body.appendChild(sharedRow.field);
        sharedAlbumsHint = el("div", "setting-hint compatibility-disabled");
        sharedAlbumsHint.textContent = "Shared albums replace the manual list while this setting is on.";
        details.insertBefore(sharedAlbumsHint, details.firstChild);
      }
      var inclusionParent: HTMLElement = details;
      if (options && options.includedPanel) {
        var included = document.createElement("details");
        included.className = "filter-nested filter-inclusions";
        included.open = false;
        var includedSummary = document.createElement("summary");
        includedSummary.textContent = "Included " + label;
        included.appendChild(includedSummary);
        details.appendChild(included);
        inclusionParent = included;
      }
      if (!options || options.showInclusionHint !== false) {
        var hint = el("div", "setting-hint");
        hint.textContent = "Any selected " + noun + " is included.";
        inclusionParent.appendChild(hint);
      }
      var timer = null;
      var editor = photoIdListField({
        label: "Selected " + label, idKey: idKey, labelKey: labelKey,
        idPlaceholder: "Paste " + noun + " UUID from Immich", labelPlaceholder: "Optional label",
        addText: "Add " + noun, removeTitle: "Remove " + noun,
        moveUpTitle: "Move up", moveDownTitle: "Move down",
        idChanges: {}, labelChanges: {}, clearChanges: {}, reorderChanges: {},
        onChange: function (_changes, delayMs) {
          clearTimeout(timer);
          timer = setTimeout(function () { saveList(editor, idKey, labelKey); }, delayMs == null ? 600 : delayMs);
        }
      });
      if (noun === "album") {
        inclusionParent.appendChild(makeImmichAlbumPicker("Add selected album", editor.addSelectedAlbum));
      }
      inclusionParent.appendChild(editor.field);
      function updateSharedAlbumsUi() {
        if (!sharedAlbumsHint) return;
        var active = !!S.shared_albums_only;
        sharedAlbumsHint.style.display = active ? "" : "none";
        inclusionParent.style.opacity = active ? ".4" : "";
        inclusionParent.inert = active;
      }
      updateSharedAlbumsUi();
      var matchingKey = noun + "_matching";
      if (String(S[matchingKey] || "").indexOf("All selected") === 0) {
        inclusionParent.appendChild(addSelect("Matching " + label, matchingKey, !supportsStructured,
          "Choose any selected item to clear the retained all-selected rule.",
          "Any selected " + noun));
      } else nativeAdminOnly: if (nativeAdmin && supportsStructured) {
        inclusionParent.appendChild(addSelect("Matching " + label, matchingKey, false, ""));
      }
      addExclusions(details, "Excluded " + label, options.excludedIdKey, options.excludedLabelKey, noun);
      if (options && options.order) {
        var order = productSelectSettingField("Album Order", "album_order");
        nativeAdminOnly: if (photoOrder) {
          var syncPhotoOrder = function () {
            order.hidden = photoOrderSelect.value !== "Random";
            photoOrderHint.hidden = !order.hidden;
          };
          compatibilityUpdates.push(syncPhotoOrder);
          syncPhotoOrder();
        }
        order.classList.add("filter-panel");
        details.appendChild(order);
      }
      updateGroupCompatibility();
      body.appendChild(details);
    }

    addGroup("Albums", "albums_enabled", "album_ids", "album_labels", "album", {
      order: true, excludedIdKey: "excluded_album_ids", excludedLabelKey: "excluded_album_labels", includedPanel: true, showInclusionHint: false,
      sharedAlbumsOnly: true
    });
    addGroup("People", "people_enabled", "person_ids", "person_labels", "person", {
      excludedIdKey: "excluded_person_ids", excludedLabelKey: "excluded_person_labels", includedPanel: true, showInclusionHint: false
    });
    addGroup("Tags", "tags_enabled", "tag_ids", "tag_labels", "tag", {
      excludedIdKey: "excluded_tag_ids", excludedLabelKey: "excluded_tag_labels", includedPanel: true, showInclusionHint: false
    });

    var inclusionGroups = addSelect("Inclusion Groups", "inclusion_matching", false, "");
    if (!supportsStructured) {
      var inclusionHint = el("div", "setting-hint compatibility-disabled");
      inclusionHint.textContent = "Matching all enabled groups with multiple any-selected people or tags requires Immich 3.2 or newer. Choose Match any enabled group, keep only one group enabled, or reduce the people and tag lists to one item.";
      inclusionGroups.appendChild(inclusionHint);
    }

    function addValueGroup(label, enabledKey, settingKey, defaultValue, disabled, reason) {
      var details = el("div", "filter-group-details");
      var valueField = addSelect(label, settingKey, disabled, reason, "Any");
      var valueControl = valueField.querySelector("select");
      var row = toggleSettingRow({
        label: "Filter by " + label, value: !!S[enabledKey],
        disabled: disabled && !S[enabledKey], disabledTitle: reason,
        getValue: function () { return !!S[enabledKey]; },
        setValue: function (value) { S[enabledKey] = value; }, details: details,
        onChange: function (value) {
          if (value && (S[settingKey] == null || S[settingKey] === "Any")) {
            S[settingKey] = defaultValue;
            valueControl.value = defaultValue;
            saveSetting(settingKey, defaultValue);
          }
          applySetting(enabledKey, value);
          if (disabled && !value) {
            row.toggle.onclick = function () {};
            row.toggle.setAttribute("aria-disabled", "true");
            row.toggle.setAttribute("tabindex", "-1");
            row.toggle.style.opacity = ".35";
          }
        }
      });
      body.appendChild(row.field);
      details.appendChild(valueField);
      details.style.display = S[enabledKey] ? "" : "none";
      body.appendChild(details);
    }
    addValueGroup("Favorites", "favorites_enabled", "favorite_mode", "Favorites only", false, "");
    addValueGroup("Rating", "rating_enabled", "minimum_rating", "1+", !supportsStructured,
      "Requires Immich server version 3.2 or newer. Choose Any to clear.");

    var locationDetails = el("div", "filter-group-details");
    var locationRow = toggleSettingRow({
      label: "Filter by Location", value: !!S.location_enabled,
      getValue: function () { return !!S.location_enabled; },
      setValue: function (value) { S.location_enabled = value; }, details: locationDetails,
      onChange: function (value) { applySetting("location_enabled", value); }
    });
    body.appendChild(locationRow.field);
    [["Country", "filter_country"], ["State / Province", "filter_state"], ["City", "filter_city"]].forEach(function (spec) {
      var f = field(spec[0]);
      var inputEl = input("text", S[spec[1]] || "", "Exact Immich value", productTextMaxLength(spec[1], 96));
      var hint = el("div", "setting-hint");
      var timer = null;
      inputEl.oninput = function () {
        var nextValue = inputEl.value.trim();
        inputEl.setCustomValidity("");
        clearTimeout(timer);
        timer = setTimeout(function () { S[spec[1]] = nextValue; applySetting(spec[1], nextValue); }, 600);
      };
      f.appendChild(inputEl); f.appendChild(hint); locationDetails.appendChild(f);
    });
    locationDetails.style.display = S.location_enabled ? "" : "none";
    body.appendChild(locationDetails);
    var content = body;
    nativeAdminOnly: if (nativeAdmin && hasWritableSetting("photo_source_mode") && hasWritableSetting("album_id")) {
      content = el("div");
      content.append(makeNativePhotoSourcePanel(), body);
    }
    filterCard = makeCollapsibleCard("Filters", content, true, filterBadge);
    syncMemoryFilterUi = function () {
      memoriesActive = S.photo_source === "Memories";
      updateMemoryFilterLock();
    };
    syncMemoryFilterUi();
    return filterCard;
  }

  function makeLegacyPhotoSourceCard() {
    // Photo Source
    var srcBody = el("div");
    var photoSourceApplyTimer = null;
    var pendingPhotoSourceSave = {
      source: false,
      album: false,
      albumLabel: false,
      albumOrder: false,
      person: false,
      personLabel: false,
      tag: false,
      tagLabel: false,
      tagMatching: false
    };
    var fSrc = field("Source");
    var srcSel = selectFromOptions(productSettingOptions("photo_source"), S.photo_source, function (v) {
      S.photo_source = v;
      albumField.style.display = v === "Album" ? "" : "none";
      albumOrderField.style.display = v === "Album" ? "" : "none";
      personField.style.display = v === "Person" ? "" : "none";
      tagField.style.display = v === "Tag" ? "" : "none";
      tagMatchingField.style.display = v === "Tag" ? "" : "none";
      schedulePhotoSourceApply(0, { source: true });
    });

    var albumOrderField = field("Album Order");
    albumOrderField.appendChild(
      selectFromOptions(productSettingOptions("album_order"), S.album_order, function (v) {
        S.album_order = v;
        schedulePhotoSourceApply(0, { albumOrder: true });
      })
    );
    albumOrderField.style.display = S.photo_source === "Album" ? "" : "none";

    var albumList = photoIdListField({
      label: "Albums",
      idKey: "album_ids",
      labelKey: "album_labels",
      idPlaceholder: "Paste album ID from Immich URL",
      labelPlaceholder: "What is it?",
      addText: "Add an album",
      removeTitle: "Remove album ID",
      moveUpTitle: "Move album up",
      moveDownTitle: "Move album down",
      idChanges: { album: true, albumLabel: true },
      labelChanges: { albumLabel: true },
      clearChanges: { album: true, albumLabel: true },
      reorderChanges: { album: true, albumLabel: true },
      onChange: function (changes, delayMs) { schedulePhotoSourceApply(delayMs, changes); }
    });
    var albumField = albumList.field;
    albumField.prepend(makeImmichAlbumPicker("Add selected album", albumList.addSelectedAlbum));
    albumField.style.display = S.photo_source === "Album" ? "" : "none";

    var personList = photoIdListField({
      label: "People",
      idKey: "person_ids",
      labelKey: "person_labels",
      idPlaceholder: "Paste person ID from Immich URL",
      labelPlaceholder: "Who is it?",
      addText: "Add a person",
      removeTitle: "Remove person ID",
      moveUpTitle: "Move person up",
      moveDownTitle: "Move person down",
      idChanges: { person: true, personLabel: true },
      labelChanges: { personLabel: true },
      clearChanges: { person: true, personLabel: true },
      reorderChanges: { person: true, personLabel: true },
      onChange: function (changes, delayMs) { schedulePhotoSourceApply(delayMs, changes); }
    });
    var personField = personList.field;
    personField.style.display = S.photo_source === "Person" ? "" : "none";

    var tagList = photoIdListField({
      label: "Tags",
      idKey: "tag_ids",
      labelKey: "tag_labels",
      idPlaceholder: "Paste tag ID from Immich URL",
      labelPlaceholder: "What tag is it?",
      addText: "Add a tag",
      removeTitle: "Remove tag ID",
      moveUpTitle: "Move tag up",
      moveDownTitle: "Move tag down",
      idChanges: { tag: true, tagLabel: true },
      labelChanges: { tagLabel: true },
      clearChanges: { tag: true, tagLabel: true },
      reorderChanges: { tag: true, tagLabel: true },
      onChange: function (changes, delayMs) { schedulePhotoSourceApply(delayMs, changes); }
    });
    var tagField = tagList.field;
    tagField.style.display = S.photo_source === "Tag" ? "" : "none";

    var tagMatchingField = field("Tag Matching");
    tagMatchingField.appendChild(
      selectFromOptions(productSettingOptions("tag_matching"), S.tag_matching, function (v) {
        S.tag_matching = v;
        schedulePhotoSourceApply(0, { tagMatching: true });
      })
    );
    tagMatchingField.style.display = S.photo_source === "Tag" ? "" : "none";

    function validatePhotoSourceInputs(changes) {
      albumList.error.textContent = "";
      personList.error.textContent = "";
      tagList.error.textContent = "";
      var srcVal = srcSel.value;
      var albumTrim = albumList.getIdsValue();
      var albumLabels = albumList.getLabelsValue();
      var personTrim = personList.getIdsValue();
      var personLabels = personList.getLabelsValue();
      var tagTrim = tagList.getIdsValue();
      var tagLabels = tagList.getLabelsValue();
      var shouldValidateAlbum = changes.album || srcVal === "Album";
      var shouldValidatePerson = changes.person || srcVal === "Person";
      var shouldValidateTag = changes.tag || srcVal === "Tag";
      if (shouldValidateAlbum && photoIdFieldTooLong(albumTrim)) {
        albumList.error.textContent = PHOTO_ID_FIELD_TOO_LONG;
        return null;
      }
      if (shouldValidatePerson && photoIdFieldTooLong(personTrim)) {
        personList.error.textContent = PHOTO_ID_FIELD_TOO_LONG;
        return null;
      }
      if (shouldValidateTag && photoIdFieldTooLong(tagTrim)) {
        tagList.error.textContent = PHOTO_ID_FIELD_TOO_LONG;
        return null;
      }
      if (srcVal === "Album" && !albumTrim) {
        albumList.error.textContent = "Add at least one album";
        return null;
      }
      if (srcVal === "Person" && !personTrim) {
        personList.error.textContent = "Add at least one person";
        return null;
      }
      if (srcVal === "Tag" && !tagTrim) {
        tagList.error.textContent = "Add at least one tag";
        return null;
      }
      if (shouldValidateAlbum && !isValidUuidList(albumTrim)) {
        albumList.error.textContent = "Invalid UUID format";
        return null;
      }
      if (changes.albumLabel && photoLabelFieldTooLong(albumLabels)) {
        albumList.error.textContent = PHOTO_LABEL_FIELD_TOO_LONG;
        return null;
      }
      if (shouldValidatePerson && !isValidUuidList(personTrim)) {
        personList.error.textContent = "Invalid UUID format";
        return null;
      }
      if (changes.personLabel && photoLabelFieldTooLong(personLabels)) {
        personList.error.textContent = PHOTO_LABEL_FIELD_TOO_LONG;
        return null;
      }
      if (shouldValidateTag && !isValidUuidList(tagTrim)) {
        tagList.error.textContent = "Invalid UUID format";
        return null;
      }
      if (changes.tagLabel && photoLabelFieldTooLong(tagLabels)) {
        tagList.error.textContent = PHOTO_LABEL_FIELD_TOO_LONG;
        return null;
      }
      return {
        source: srcVal,
        albumOrder: S.album_order,
        albumIds: albumTrim,
        albumLabels: albumLabels,
        personIds: personTrim,
        personLabels: personLabels,
        tagIds: tagTrim,
        tagLabels: tagLabels,
        tagMatching: S.tag_matching
      };
    }
    function applyPhotoSourceInputs() {
      var changes = {
        source: pendingPhotoSourceSave.source,
        album: pendingPhotoSourceSave.album,
        albumLabel: pendingPhotoSourceSave.albumLabel,
        albumOrder: pendingPhotoSourceSave.albumOrder,
        person: pendingPhotoSourceSave.person,
        personLabel: pendingPhotoSourceSave.personLabel,
        tag: pendingPhotoSourceSave.tag,
        tagLabel: pendingPhotoSourceSave.tagLabel,
        tagMatching: pendingPhotoSourceSave.tagMatching
      };
      var vals = validatePhotoSourceInputs(changes);
      // Keep the complete pending change set when validation fails. A user can
      // select Album/Person/Tag before adding its first ID; the later valid ID
      // edit must save both the ID and that original source selection.
      if (!vals) return;
      pendingPhotoSourceSave = {
        source: false,
        album: false,
        albumLabel: false,
        albumOrder: false,
        person: false,
        personLabel: false,
        tag: false,
        tagLabel: false,
        tagMatching: false
      };
      var requests = [];
      if (changes.source) {
        requests.push(saveSetting("photo_source", vals.source));
      }
      if (changes.album) {
        requests.push(saveSetting("album_ids", vals.albumIds));
      }
      if (changes.albumLabel) {
        requests.push(saveSetting("album_labels", vals.albumLabels));
      }
      if (changes.albumOrder) {
        requests.push(saveSetting("album_order", vals.albumOrder));
      }
      if (changes.person) {
        requests.push(saveSetting("person_ids", vals.personIds));
      }
      if (changes.personLabel) {
        requests.push(saveSetting("person_labels", vals.personLabels));
      }
      if (changes.tag) {
        requests.push(saveSetting("tag_ids", vals.tagIds));
      }
      if (changes.tagLabel) {
        requests.push(saveSetting("tag_labels", vals.tagLabels));
      }
      if (changes.tagMatching) {
        requests.push(saveSetting("tag_matching", vals.tagMatching));
      }
      if (!requests.length) return;
      Promise.all(requests).then(function () {
        if (changes.source || changes.album || changes.albumOrder || changes.person ||
            changes.tag || changes.tagMatching)
          return applyPhotoSource();
      }).catch(reportSettingSaveFailure);
    }
    function schedulePhotoSourceApply(delayMs, changes) {
      if (changes) {
        pendingPhotoSourceSave.source = pendingPhotoSourceSave.source || !!changes.source;
        pendingPhotoSourceSave.album = pendingPhotoSourceSave.album || !!changes.album;
        pendingPhotoSourceSave.albumLabel = pendingPhotoSourceSave.albumLabel || !!changes.albumLabel;
        pendingPhotoSourceSave.albumOrder = pendingPhotoSourceSave.albumOrder || !!changes.albumOrder;
        pendingPhotoSourceSave.person = pendingPhotoSourceSave.person || !!changes.person;
        pendingPhotoSourceSave.personLabel = pendingPhotoSourceSave.personLabel || !!changes.personLabel;
        pendingPhotoSourceSave.tag = pendingPhotoSourceSave.tag || !!changes.tag;
        pendingPhotoSourceSave.tagLabel = pendingPhotoSourceSave.tagLabel || !!changes.tagLabel;
        pendingPhotoSourceSave.tagMatching = pendingPhotoSourceSave.tagMatching || !!changes.tagMatching;
      }
      photoSourceApplyTimer = schedulePhotoSetting(photoSourceApplyTimer, applyPhotoSourceInputs, delayMs == null ? 600 : delayMs);
    }

    fSrc.appendChild(srcSel);
    srcBody.appendChild(fSrc);
    srcBody.appendChild(albumOrderField);
    srcBody.appendChild(albumField);
    srcBody.appendChild(personField);
    srcBody.appendChild(tagField);
    srcBody.appendChild(tagMatchingField);

    return makeCollapsibleCard("Photo Source", srcBody, true);

  }

  function appendDateFilterControls(parent, onEnabledChange) {
    var DATE_RE = /^\d{4}-\d{2}-\d{2}$/;
    function isValidDate(s) {
      nativeAdminOnly: if (nativeAdmin) return isValidNativeCaptureDate(s);
      if (!DATE_RE.test(s)) return false;
      var parts = s.split("-");
      var d = new Date(Number(parts[0]), Number(parts[1]) - 1, Number(parts[2]));
      return d.getFullYear() === Number(parts[0]) && d.getMonth() === Number(parts[1]) - 1 && d.getDate() === Number(parts[2]);
    }
    var filterBody = el("div", "filter-group-details");
    var filterApplyTimer = null;
    var filterDetails = el("div");
    var filterToggle = toggleSettingRow({
      label: "Filter by Date",
      value: S.date_filter_enabled,
      getValue: function () { return S.date_filter_enabled; },
      setValue: function (value) { S.date_filter_enabled = value; },
      details: filterBody,
      onChange: function () {
        if (onEnabledChange) onEnabledChange();
        scheduleFilterApply();
      }
    });
    parent.appendChild(filterToggle.field);

    var fFilterMode = field("Mode");
    var modeVal = S.date_filter_mode;
    var modeSegment = segmentedControl(productSettingOptions("date_filter_mode"), modeVal, function (v) {
      modeVal = v;
      updateFilterModeDisplay(v);
      scheduleFilterApply();
    }, function (v) {
      return v === "Relative Range" ? "Relative" : "Fixed";
    });
    fFilterMode.appendChild(modeSegment);
    filterDetails.appendChild(fFilterMode);

    var fixedWrap = el("div");
    var fDateFrom = field("From");
    var dateFromInput = document.createElement("input");
    dateFromInput.type = "date";
    dateFromInput.value = S.date_from || "";
    dateFromInput.placeholder = "YYYY-MM-DD";
    dateFromInput.maxLength = productTextMaxLength("date_from", 10);
    var dateFromError = el("div", "field-error");
    fDateFrom.appendChild(dateFromInput);
    fDateFrom.appendChild(dateFromError);
    fixedWrap.appendChild(fDateFrom);

    var fDateTo = field("Until");
    var dateToInput = document.createElement("input");
    dateToInput.type = "date";
    dateToInput.value = S.date_to || "";
    dateToInput.placeholder = "YYYY-MM-DD";
    dateToInput.maxLength = productTextMaxLength("date_to", 10);
    nativeAdminOnly: if (nativeAdmin) {
      dateFromInput.min = dateToInput.min = "0002-01-01";
      dateFromInput.max = dateToInput.max = "9998-12-31";
    }
    var dateToError = el("div", "field-error");
    fDateTo.appendChild(dateToInput);
    fDateTo.appendChild(dateToError);
    fixedWrap.appendChild(fDateTo);
    filterDetails.appendChild(fixedWrap);

    var relativeWrap = el("div", "filter-relative-row");
    var fRelativeAmount = field("Last");
    var relativeAmountInput = document.createElement("input");
    var relativeAmountMin = productNumberMin("relative_amount", 1);
    var relativeAmountMax = productNumberMax("relative_amount", 120);
    var relativeAmountStep = productNumberStep("relative_amount", 1);
    relativeAmountInput.type = "number";
    relativeAmountInput.min = String(relativeAmountMin);
    relativeAmountInput.max = String(relativeAmountMax);
    relativeAmountInput.step = String(relativeAmountStep);
    relativeAmountInput.value = String(S.relative_amount || 1);
    var relativeAmountError = el("div", "field-error");
    fRelativeAmount.appendChild(relativeAmountInput);
    fRelativeAmount.appendChild(relativeAmountError);
    relativeWrap.appendChild(fRelativeAmount);

    var fRelativeUnit = field("Unit");
    var relativeUnitSelect = selectFromOptions(productSettingOptions("relative_unit"), S.relative_unit, function () {
      scheduleFilterApply();
    });
    fRelativeUnit.appendChild(relativeUnitSelect);
    relativeWrap.appendChild(fRelativeUnit);
    filterDetails.appendChild(relativeWrap);

    function updateFilterModeDisplay(mode) {
      fixedWrap.style.display = mode === "Relative Range" ? "none" : "";
      relativeWrap.style.display = mode === "Relative Range" ? "" : "none";
    }
    updateFilterModeDisplay(S.date_filter_mode);

    var filterError = el("div", "field-error");
    filterDetails.appendChild(filterError);

    dateFromInput.onchange = scheduleFilterApply;
    dateToInput.onchange = scheduleFilterApply;
    relativeAmountInput.onchange = scheduleFilterApply;

    function readFilterValues() {
      dateFromError.textContent = "";
      dateToError.textContent = "";
      relativeAmountError.textContent = "";
      filterError.textContent = "";
      var fromVal = dateFromInput.value.trim();
      var toVal = dateToInput.value.trim();
      var amountVal = Math.round(Number(relativeAmountInput.value));
      var unitVal = relativeUnitSelect.value;
      if (S.date_filter_enabled && modeVal === "Fixed Range" && fromVal && !isValidDate(fromVal)) {
        dateFromError.textContent = "Invalid date — use YYYY-MM-DD";
        return null;
      }
      if (S.date_filter_enabled && modeVal === "Fixed Range" && toVal && !isValidDate(toVal)) {
        dateToError.textContent = "Invalid date — use YYYY-MM-DD";
        return null;
      }
      if (S.date_filter_enabled && modeVal === "Fixed Range" && fromVal && toVal && fromVal > toVal) {
        filterError.textContent = "From must not be after Until";
        return null;
      }
      if (S.date_filter_enabled && modeVal === "Relative Range" &&
          (!amountVal || amountVal < relativeAmountMin || amountVal > relativeAmountMax)) {
        relativeAmountError.textContent = "Enter a whole number from " + relativeAmountMin + " to " + relativeAmountMax;
        return null;
      }
      return { from: fromVal, to: toVal, amount: amountVal || relativeAmountMin, unit: unitVal };
    }

    function applyFilterSettings() {
      var vals = readFilterValues();
      if (!vals) return;
      saveSettingValues({
        date_filter_enabled: S.date_filter_enabled,
        date_filter_mode: modeVal,
        date_from: vals.from,
        date_to: vals.to,
        relative_amount: vals.amount,
        relative_unit: vals.unit
      }).then(applyPhotoSource).catch(reportSettingSaveFailure);
    }

    function scheduleFilterApply() {
      filterApplyTimer = schedulePhotoSetting(filterApplyTimer, applyFilterSettings, 300);
    }

    filterBody.appendChild(filterDetails);
    filterBody.style.display = S.date_filter_enabled ? "" : "none";
    parent.appendChild(filterBody);
  }

  function makePortraitPairingCard() {
    var pairingBody = el("div");
    var portraitRotationActive = isPortraitScreenRotation(effectiveScreenRotationForUi());
    var pairingEnabled = S.portrait_pairing && !portraitRotationActive;
    var pairingOptionsBody = el("div", "portrait-pairing-options");
    var pairingBadge = makeBadge(pairingEnabled);
    var pairingToggle = toggleSettingRow({
      label: "Portrait Pairing",
      value: pairingEnabled,
      getValue: function () { return S.portrait_pairing; },
      setValue: function (value) { S.portrait_pairing = value; },
      disabled: portraitRotationActive,
      disabledTitle: "Portrait pairing is disabled while the screen is in portrait rotation",
      onChange: function () {
        pairingOptionsBody.style.display = S.portrait_pairing && !portraitRotationActive ? "" : "none";
        setBadgeActive(pairingBadge, S.portrait_pairing && !portraitRotationActive);
        saveSetting("portrait_pairing", S.portrait_pairing);
      }
    });

    var pairingOptionsDisabledTitle = portraitRotationActive
      ? "Portrait pairing is disabled while the screen is in portrait rotation"
      : "Turn on Portrait Pairing to use this option";

    pairingOptionsBody.appendChild(toggleSettingRow({
      label: "Show Paired Portraits Only",
      value: S.portrait_pairs_only,
      getValue: function () { return S.portrait_pairs_only; },
      setValue: function (value) { S.portrait_pairs_only = value; },
      disabled: portraitRotationActive,
      disabledTitle: pairingOptionsDisabledTitle,
      onChange: function () {
        saveSetting("portrait_pairs_only", S.portrait_pairs_only);
      }
    }).field);

    var fPairingRange = field("Pairing Range");
    var pairingRangeSelect = selectFromOptions(
      productSettingOptions("portrait_pairing_range"),
      S.portrait_pairing_range,
      function (v) { saveSetting("portrait_pairing_range", v); },
      function (v) { return v.replace(/^Within /, "±"); }
    );
    pairingRangeSelect.disabled = portraitRotationActive;
    if (portraitRotationActive) pairingRangeSelect.title = pairingOptionsDisabledTitle;
    fPairingRange.appendChild(pairingRangeSelect);
    pairingOptionsBody.appendChild(fPairingRange);
    window["espframeNativePortraitPairing"]?.(pairingOptionsBody, field, selectFromOptions, nativeSettings, S, saveSetting);

    pairingBody.appendChild(pairingToggle.field);
    pairingOptionsBody.style.display = pairingEnabled ? "" : "none";
    pairingBody.appendChild(pairingOptionsBody);
    var pairingCard = makeCollapsibleCard("Portrait Pairing", pairingBody, true, pairingBadge);
    return pairingCard;
  }

  function makeLayoutCard() {
    var photoBody = el("div");

    var fPhotoOrientation = field("Display Photos");
    fPhotoOrientation.appendChild(
      selectFromOptions(productSettingOptions("photo_orientation"), S.photo_orientation, function (v) {
        saveSetting("photo_orientation", v);
      })
    );
    photoBody.appendChild(fPhotoOrientation);

    var fDisplayMode = field("Display Mode");
    fDisplayMode.appendChild(
      selectFromOptions(productSettingOptions("display_mode"), S.display_mode, function (v) {
        saveSetting("display_mode", v);
      }, function (v) {
        return v === "Fill" ? "Crop to fit" : "Show full image";
      })
    );
    photoBody.appendChild(fDisplayMode);

    nativeAdminOnly: if (nativeSettings.has("single_portrait_framing")) {
      var fSinglePortrait = field("Single portrait framing");
      fSinglePortrait.appendChild(singlePortraitFramingSelect(S.single_portrait_framing, function (v) {
        saveSetting("single_portrait_framing", v);
      }));
      photoBody.appendChild(fSinglePortrait);
    }

    var fTransition = field("Transition");
    fTransition.appendChild(
      selectFromOptions(productSettingOptions("transition"), S.transition, function (v) {
        saveSetting("transition", v);
      })
    );
    photoBody.appendChild(fTransition);

    var fTransitionSpeed = field("Transition Speed");
    fTransitionSpeed.appendChild(
      selectFromOptions(productSettingOptions("transition_speed"), S.transition_speed, function (v) {
        saveSetting("transition_speed", v);
      }, function (v) {
        if (v === "Fast") return "Fast (0.5s)";
        if (v === "Slow") return "Slow (1.5s)";
        return v === "Normal" ? "Normal (1s)" : v;
      })
    );
    photoBody.appendChild(fTransitionSpeed);

    return makeCollapsibleCard("Photo Display", photoBody, true);
  }

  function makeMetadataCard() {
    function displayIsActive() {
      return S.show_clock || S.photo_metadata_date_enabled || S.photo_metadata_location_enabled ||
        (hasWritableSetting("photo_metadata_album_enabled") && S.photo_metadata_album_enabled);
    }
    var displayBadge = makeBadge(displayIsActive());
    var displayBody = el("div");
    var metadataDateDetails = el("div");
    var fMetadataDateTakenFormat = null;
    var fMetadataLocationFormat = null;

    function refreshMetadataDetails() {
      metadataDateDetails.style.display = S.photo_metadata_date_enabled ? "" : "none";
      if (fMetadataDateTakenFormat) {
        fMetadataDateTakenFormat.style.display =
          S.photo_metadata_date_enabled && S.photo_metadata_date_format === "Date Taken" ? "" : "none";
      }
      if (fMetadataLocationFormat) {
        fMetadataLocationFormat.style.display = S.photo_metadata_location_enabled ? "" : "none";
      }
      displayBadge.className = "on-badge" + (displayIsActive() ? " active" : "");
    }

    var fMetadataDate = toggleSettingRow({
      label: "Date",
      value: S.photo_metadata_date_enabled,
      getValue: function () { return S.photo_metadata_date_enabled; },
      setValue: function (value) { S.photo_metadata_date_enabled = value; },
      onChange: function () {
        refreshMetadataDetails();
        saveSetting("photo_metadata_date_enabled", S.photo_metadata_date_enabled);
      }
    }).field;

    var fMetadataDateFormat = field("Date Format");
    fMetadataDateFormat.appendChild(
      selectFromOptions(productSettingOptions("photo_metadata_date_format"), S.photo_metadata_date_format, function (v) {
        saveSetting("photo_metadata_date_format", v);
        refreshMetadataDetails();
      })
    );
    metadataDateDetails.appendChild(fMetadataDateFormat);

    fMetadataDateTakenFormat = field("Date Taken Format");
    fMetadataDateTakenFormat.appendChild(
      selectFromOptions(productSettingOptions("photo_metadata_date_taken_format"), S.photo_metadata_date_taken_format, function (v) {
        saveSetting("photo_metadata_date_taken_format", v);
      })
    );
    metadataDateDetails.appendChild(fMetadataDateTakenFormat);

    var fMetadataLocation = toggleSettingRow({
      label: "Location",
      value: S.photo_metadata_location_enabled,
      getValue: function () { return S.photo_metadata_location_enabled; },
      setValue: function (value) { S.photo_metadata_location_enabled = value; },
      onChange: function () {
        refreshMetadataDetails();
        saveSetting("photo_metadata_location_enabled", S.photo_metadata_location_enabled);
      }
    }).field;
    displayBody.appendChild(toggleSettingRow({
      label: "Show Clock",
      value: S.show_clock,
      getValue: function () { return S.show_clock; },
      setValue: function (value) { S.show_clock = value; },
      badge: displayBadge,
      badgeActive: displayIsActive,
      onChange: function () { saveSetting("show_clock", S.show_clock); }
    }).field);
    displayBody.appendChild(fMetadataLocation);
    nativeAdminOnly: if (nativeSettings.has("photo_metadata_location_format")) {
      fMetadataLocationFormat = field("Location Format");
      fMetadataLocationFormat.appendChild(
        selectFromOptions(["City, Country", "City", "Country"], S.photo_metadata_location_format, function (v) {
          saveSetting("photo_metadata_location_format", v);
        })
      );
      displayBody.appendChild(fMetadataLocationFormat);
    }
    displayBody.appendChild(fMetadataDate);
    displayBody.appendChild(metadataDateDetails);
    if (hasWritableSetting("photo_metadata_album_enabled")) {
      displayBody.appendChild(toggleSettingRow({
        label: "Album",
        value: S.photo_metadata_album_enabled,
        getValue: function () { return S.photo_metadata_album_enabled; },
        setValue: function (value) { S.photo_metadata_album_enabled = value; },
        onChange: function () {
          refreshMetadataDetails();
          saveSetting("photo_metadata_album_enabled", S.photo_metadata_album_enabled);
        }
      }).field);
    }
    nativeAdminOnly: if (nativeSettings.has("text_shadow_level")) {
      metadataDateDetails.classList.add("field");
      displayBody.appendChild(rangeSettingField("Text Shadow", "text_shadow_level", {
        minFallback: 0,
        maxFallback: 100,
        stepFallback: 1,
        valueSuffix: "%"
      }).field);
    }

    refreshMetadataDetails();
    return makeCollapsibleCard("Display", displayBody, true, displayBadge);

  }
