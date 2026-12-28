  // --- SSE live updates (after render) ---

  function handleLiveEvent(d) {
    if (!d || !d.id) return;
    var id = d.id;
    var stateSpec = ENTITY_STATE_MAP[id];
    if (id === "update/Firmware: Update") {
      refreshFirmwareUi();
    } else if (stateSpec && stateSpec.key === "firmware_device") {
      S.firmware_versions_loaded = false;
      S.firmware_version_options = [];
      fetchPublicFirmwareVersions();
    } else if (id === "text_sensor/Firmware: Version") {
      refreshFirmwareUi();
    } else if (stateSpec && (
      stateSpec.key === "c6_current_firmware" ||
      stateSpec.key === "c6_available_firmware" ||
      stateSpec.key === "c6_update_status" ||
      stateSpec.key === "c6_auto_update"
    )) {
      refreshC6FirmwareUi();
    } else if (id === "light/Screen: Backlight") {
      S.backlight_on = d.state === "ON";
      if (d.brightness != null) {
        S.brightness = Math.round((d.brightness / 255) * 100);
        S.brightness_current = S.brightness;
      }
    } else if (id === "switch/Clock: Show") {
      settingSaves.receive("show_clock", d.state === "ON" || d.value === true);
    } else if (id === "text_sensor/Screen: Sunrise") {
      S.sunrise = d.value || d.state || "";
      updateSunInfoElement(document.getElementById("sun-info"));
    } else if (id === "text_sensor/Screen: Sunset") {
      S.sunset = d.value || d.state || "";
      updateSunInfoElement(document.getElementById("sun-info"));
    } else if (stateSpec && (stateSpec.key === "wireguard_connected" || stateSpec.key === "wireguard_tunnel_enabled" ||
      stateSpec.key === "wireguard_handshake_age")) {
      applyEntityToState(d);
      updateWireguardStatusFromPage();
    } else if (stateSpec && LIVE_RENDER_STATE_KEYS.indexOf(stateSpec.key) !== -1) {
      applyEntityToState(d);
      renderSettingsAfterEditing();
    } else if (stateSpec && LIVE_RENDER_STATE_PREFIXES.some(function (prefix) {
      return stateSpec.key.indexOf(prefix) === 0;
    })) {
      renderSettingsAfterEditing();
    }
  }

  function updateSunInfoElement(el) {
    if (!el) return;
    if (!S.sunrise && !S.sunset) {
      el.style.display = "none";
      return;
    }
    el.style.display = "";
    var t = "";
    if (S.sunrise) t += "Sunrise: " + esc(S.sunrise);
    if (S.sunrise && S.sunset) t += " \u00a0/\u00a0 ";
    if (S.sunset) t += "Sunset: " + esc(S.sunset);
    el.innerHTML = t;
  }

  // --- Hour formatting ---

  function formatHour(h) {
    h = Math.round(h);
    if (h === 0) return "12:00 AM";
    if (h < 12) return h + ":00 AM";
    if (h === 12) return "12:00 PM";
    return (h - 12) + ":00 PM";
  }

  function normalizeScheduleWakeTimeout(value) {
    var seconds = Math.round(Number(value));
    var fallback = PRODUCT_SETTINGS && PRODUCT_SETTINGS.schedule_wake_timeout &&
      PRODUCT_SETTINGS.schedule_wake_timeout.default !== undefined
      ? PRODUCT_SETTINGS.schedule_wake_timeout.default
      : 60;
    var min = productNumberMin("schedule_wake_timeout", 10);
    var max = productNumberMax("schedule_wake_timeout", 3600);
    if (!seconds) seconds = Number(fallback);
    if (seconds < min) seconds = min;
    if (seconds > max) seconds = max;
    return seconds;
  }

  function formatDurationSeconds(seconds) {
    seconds = normalizeScheduleWakeTimeout(seconds);
    if (seconds < 60) return seconds + " seconds";
    if (seconds % 60 === 0) {
      var minutes = seconds / 60;
      return minutes + (minutes === 1 ? " minute" : " minutes");
    }
    return seconds + " seconds";
  }

  // --- Select helpers ---

  __ESPFRAME_SHARED_CONTROL_SELECT__

  function productSelectSettingField(labelText, key, options?) {
    var opts = options || {};
    var f = field(labelText);
    var current = opts.current !== undefined ? opts.current : S[key];
    f.appendChild(
      selectFromOptions(productSettingOptions(key, opts.includeDeveloper), current, function (v) {
        saveSetting(key, v);
        if (opts.onChange) opts.onChange(v);
      }, opts.optionDisplayFn)
    );
    return f;
  }

  function nativeDurationSettingField(label: string, options: string[], current: string,
    toSeconds: (value: string) => number, format: (value: string) => string,
    min: number, max: number, save: (seconds: number) => void) {
    var preset = field(label);
    var exact = field("Exact duration (seconds)");
    var seconds = el("input");
    seconds.type = "number";
    seconds.min = String(min);
    seconds.max = String(max);
    seconds.step = "1";
    seconds.required = true;
    seconds.value = String(toSeconds(current));
    seconds.onchange = function () {
      if (seconds.reportValidity()) save(seconds.valueAsNumber);
    };
    exact.appendChild(seconds);
    exact.hidden = options.indexOf(current) !== -1;
    preset.appendChild(selectFromOptions(options.concat("Custom"), exact.hidden ? current : "Custom", function (value) {
      exact.hidden = value !== "Custom";
      if (exact.hidden) {
        var selected = toSeconds(value);
        seconds.value = String(selected);
        save(selected);
      } else {
        seconds.focus();
      }
    }, function (value) { return value === "Custom" ? value : format(value); }));
    var wrapper = el("div");
    wrapper.append(preset, exact);
    return wrapper;
  }

  function segmentedControl(options, current, onChange, optionDisplayFn?) {
    var display = optionDisplayFn || function (o) { return o; };
    var seg = el("div", "segment");
    function setActive(value) {
      Array.prototype.forEach.call(seg.children, function (button) {
        var active = button.dataset.value === value;
        button.className = active ? "active" : "";
        button.setAttribute("aria-pressed", active ? "true" : "false");
      });
    }
    options.forEach(function (o) {
      var btn = document.createElement("button");
      btn.type = "button";
      btn.dataset.value = o;
      btn.textContent = display(o);
      btn.setAttribute("aria-pressed", o === current ? "true" : "false");
      btn.onclick = function () {
        setActive(o);
        onChange(o);
      };
      seg.appendChild(btn);
    });
    setActive(current);
    return seg;
  }

  function timezoneSelect(options, current, onChange) {
    current = normalizeTimezoneOption(current);
    return selectFromOptions(options, current, function (v) {
      onChange(normalizeTimezoneOption(v));
    }, function (o) {
      return timezoneDisplayLabel(o);
    });
  }

  function normalizeTimezoneOption(value) {
    if (value === "Asia/Almaty (GMT+6)") return "Asia/Almaty (GMT+5)";
    return value;
  }

  function timezoneDisplayLabel(option) {
    var label = (S.tz_labels && S.tz_labels[option]) || option;
    return label.replace(/_/g, " ");
  }

  // --- Helpers ---

  __ESPFRAME_SHARED_CONTROL_ELEMENT__

  function makeBadge(isActive, text?, label?) {
    var badge = el("span", "on-badge" + (isActive ? " active" : ""));
    badge.textContent = text || "On";
    if (label) badge.setAttribute("aria-label", label);
    return badge;
  }

  function setBadgeActive(badge, isActive) {
    if (!badge) return;
    badge.className = "on-badge" + (isActive ? " active" : "");
  }

  function makeDisclosureBadge(text, label) {
    var badge = el("span", "disclosure-badge");
    if (label) badge.setAttribute("aria-label", label);
    badge.appendChild(el("span", "disclosure-badge-dot"));
    badge.appendChild(document.createTextNode(text));
    return badge;
  }

  function setDisclosureBadgeActive(badge, isActive) {
    if (!badge) return;
    badge.className = "disclosure-badge" + (isActive ? " active" : " hidden");
  }

  function makeInlineDisclosure(title, bodyElement, defaultOpen, badgeEl?) {
    var panel = el("div", "inline-disclosure" + (defaultOpen ? " open" : ""));
    var disclosureButton = el("button", "inline-disclosure-button");
    disclosureButton.type = "button";
    disclosureButton.setAttribute("aria-expanded", defaultOpen ? "true" : "false");
    var titleEl = el("span");
    titleEl.textContent = title;
    var rightWrap = el("span", "inline-disclosure-right");
    if (badgeEl) rightWrap.appendChild(badgeEl);
    var chevron = el("span", "inline-disclosure-chevron");
    chevron.innerHTML = "<svg viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"2.5\" stroke-linecap=\"round\" stroke-linejoin=\"round\"><path d=\"M6 9l6 6 6-6\"/></svg>";
    rightWrap.appendChild(chevron);
    disclosureButton.appendChild(titleEl);
    disclosureButton.appendChild(rightWrap);
    var body = el("div", "inline-disclosure-body");
    body.appendChild(bodyElement);
    bindDisclosure(disclosureButton, panel, body, "open", true);
    panel.appendChild(disclosureButton);
    panel.appendChild(body);
    return panel;
  }

  __ESPFRAME_SHARED_CONTROL_ACTIONS__

  function actionRow(labelEl, actionEl) {
    var row = el("div", "field fw-row");
    row.appendChild(labelEl);
    row.appendChild(actionEl);
    return row;
  }

  function textLabel(prefix, value) {
    var label = el("span", "fw-label");
    if (prefix) {
      var prefixEl = el("span");
      prefixEl.style.color = "var(--text2)";
      prefixEl.textContent = prefix;
      label.appendChild(prefixEl);
      label.appendChild(document.createTextNode(" " + value));
    } else {
      label.textContent = value;
    }
    return label;
  }

  function toggleSettingRow(options) {
    var opts = options || {};
    var f = field("");
    var row = el("div", "toggle-row");
    var label = el("span");
    label.textContent = opts.label || "";
    var getValue = opts.getValue || function () { return !!opts.value; };
    var setValue = opts.setValue || function (value) { opts.value = value; };
    var toggle = el("div", opts.value ? "toggle on" : "toggle");
    toggle.setAttribute("role", "switch");
    toggle.setAttribute("tabindex", opts.disabled ? "-1" : "0");
    toggle.setAttribute("aria-checked", opts.value ? "true" : "false");
    toggle.setAttribute("aria-label", opts.label || "Toggle setting");
    if (opts.disabled) {
      toggle.style.opacity = ".35";
      toggle.style.cursor = "not-allowed";
      if (opts.disabledTitle) toggle.title = opts.disabledTitle;
    }
    toggle.onclick = function () {
      if (opts.disabled) return;
      var next = !getValue();
      setValue(next);
      toggle.className = next ? "toggle on" : "toggle";
      toggle.setAttribute("aria-checked", next ? "true" : "false");
      if (opts.details) opts.details.style.display = next ? "" : "none";
      if (opts.badge) setBadgeActive(opts.badge, opts.badgeActive ? opts.badgeActive() : next);
      if (opts.onChange) opts.onChange(next);
    };
    toggle.onkeydown = function (event) {
      if (event.key === "Enter" || event.key === " ") {
        event.preventDefault();
        toggle.click();
      }
    };
    row.appendChild(label);
    row.appendChild(toggle);
    f.appendChild(row);
    return { field: f, toggle: toggle };
  }

  function rangeSettingField(labelText, key, options?) {
    var opts = options || {};
    var f = field(labelText || "");
    var rw = el("div", "range-wrap");
    if (opts.leftLabel) {
      var left = el("span", "range-label");
      left.textContent = opts.leftLabel;
      rw.appendChild(left);
    }
    var slider = document.createElement("input");
    slider.type = "range";
    slider.min = productNumberMin(key, opts.minFallback);
    slider.max = productNumberMax(key, opts.maxFallback);
    slider.step = productNumberStep(key, opts.stepFallback);
    nativeAdminOnly: if (nativeAdmin) slider.step = "1";
    slider.value = S[key];
    rw.appendChild(slider);
    if (opts.rightLabel) {
      var right = el("span", "range-label");
      right.textContent = opts.rightLabel;
      rw.appendChild(right);
    }
    if (opts.valueSuffix != null) {
      var value = el("span", "range-val");
      value.textContent = Math.round(S[key]) + opts.valueSuffix;
      slider.oninput = function () {
        value.textContent = slider.value + opts.valueSuffix;
      };
      rw.appendChild(value);
    }
    slider.onchange = function () {
      saveSetting(key, slider.value);
      if (opts.onChange) opts.onChange(slider.value);
    };
    f.appendChild(rw);
    return { field: f, input: slider };
  }

  function hourSelectSettingField(labelText, key) {
    var min = productNumberMin(key, 0);
    var max = productNumberMax(key, 23);
    var options = [];
    for (var h = min; h <= max; h++) options.push(h);
    var f = field(labelText);
    f.appendChild(
      selectFromOptions(options, Math.round(S[key]), function (v) {
        saveSetting(key, parseInt(v));
      }, formatHour)
    );
    return f;
  }

  function makeFieldError() {
    return el("div", "field-error");
  }

  function photoIdListField(options) {
    var opts = options || {};
    var f = field(opts.label);
    var list = el("div", "photo-id-list");
    var idInputs = [];
    var labelInputs = [];
    var error = makeFieldError();
    var moveUpIcon = "<svg viewBox=\"0 0 24 24\" width=\"18\" height=\"18\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"2\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\"><path d=\"M12 19V5\"/><path d=\"M5 12l7-7 7 7\"/></svg>";
    var moveDownIcon = "<svg viewBox=\"0 0 24 24\" width=\"18\" height=\"18\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"2\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\"><path d=\"M12 5v14\"/><path d=\"M19 12l-7 7-7-7\"/></svg>";
    var removeIcon = "<svg viewBox=\"0 0 24 24\" width=\"18\" height=\"18\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"2\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\"><path d=\"M3 6h18\"/><path d=\"M8 6V4h8v2\"/><path d=\"M19 6l-1 14H6L5 6\"/><path d=\"M10 11v5\"/><path d=\"M14 11v5\"/></svg>";

    function notify(changes, delayMs?) {
      if (opts.onChange) opts.onChange(changes, delayMs);
    }

    function refreshRowButtons() {
      var rows = Array.prototype.slice.call(list.querySelectorAll(".photo-id-row"));
      rows.forEach(function (row, index) {
        var removeBtn = row.querySelector(".photo-id-remove");
        var moveUpBtn = row.querySelector(".photo-id-move-up");
        var moveDownBtn = row.querySelector(".photo-id-move-down");
        if (removeBtn) removeBtn.disabled = idInputs.length <= 1 && !opts.allowClearLast;
        if (moveUpBtn) moveUpBtn.disabled = !!opts.disableEditing || index === 0;
        if (moveDownBtn) moveDownBtn.disabled = !!opts.disableEditing || index === rows.length - 1;
      });
    }

    function movePhotoIdRow(row, direction) {
      var rows = Array.prototype.slice.call(list.querySelectorAll(".photo-id-row"));
      var fromIndex = rows.indexOf(row);
      var toIndex = fromIndex + direction;
      if (fromIndex < 0 || toIndex < 0 || toIndex >= rows.length) return;

      var movedId = idInputs.splice(fromIndex, 1)[0];
      var movedLabel = labelInputs.splice(fromIndex, 1)[0];
      idInputs.splice(toIndex, 0, movedId);
      labelInputs.splice(toIndex, 0, movedLabel);

      if (direction < 0) {
        list.insertBefore(row, rows[toIndex]);
      } else {
        list.insertBefore(rows[toIndex], row);
      }
      refreshRowButtons();
      connectFieldLabels(f);
      notify(opts.reorderChanges, 0);
    }

    function addRow(value, labelValue) {
      var row = el("div", "photo-id-row");
      var fields = el("div", "photo-id-fields");
      var idInput = input("text", value || "", opts.idPlaceholder, MAX_PHOTO_ID_FIELD_LENGTH);
      var labelInput = input("text", labelValue || "", opts.labelPlaceholder, MAX_PHOTO_ID_FIELD_LENGTH);
      idInput.readOnly = !!opts.disableEditing;
      labelInput.readOnly = !!opts.disableEditing;
      var actions = el("div", "photo-id-row-actions");
      var moveUpTitle = opts.moveUpTitle || "Move up";
      var moveDownTitle = opts.moveDownTitle || "Move down";
      var moveUpBtn = el("button", "btn btn-secondary btn-icon photo-id-move-up");
      moveUpBtn.type = "button";
      moveUpBtn.innerHTML = moveUpIcon;
      moveUpBtn.title = moveUpTitle;
      moveUpBtn.setAttribute("aria-label", moveUpTitle);
      moveUpBtn.onclick = function () {
        movePhotoIdRow(row, -1);
      };
      var moveDownBtn = el("button", "btn btn-secondary btn-icon photo-id-move-down");
      moveDownBtn.type = "button";
      moveDownBtn.innerHTML = moveDownIcon;
      moveDownBtn.title = moveDownTitle;
      moveDownBtn.setAttribute("aria-label", moveDownTitle);
      moveDownBtn.onclick = function () {
        movePhotoIdRow(row, 1);
      };
      var removeBtn = el("button", "btn btn-secondary btn-icon");
      removeBtn.classList.add("photo-id-remove");
      removeBtn.type = "button";
      removeBtn.innerHTML = removeIcon;
      removeBtn.title = opts.removeTitle;
      removeBtn.setAttribute("aria-label", opts.removeTitle);
      removeBtn.onclick = function () {
        if (idInputs.length <= 1) {
          idInput.value = "";
          labelInput.value = "";
          notify(opts.clearChanges, 0);
          return;
        }
        var removeIndex = idInputs.indexOf(idInput);
        idInputs.splice(removeIndex, 1);
        labelInputs.splice(removeIndex, 1);
        row.parentNode.removeChild(row);
        refreshRowButtons();
        connectFieldLabels(f);
        notify(opts.clearChanges, 0);
      };
      idInput.oninput = function () {
        notify(opts.idChanges);
      };
      labelInput.oninput = function () {
        notify(opts.labelChanges);
      };
      fields.appendChild(idInput);
      fields.appendChild(labelInput);
      row.appendChild(fields);
      actions.appendChild(moveUpBtn);
      actions.appendChild(moveDownBtn);
      actions.appendChild(removeBtn);
      row.appendChild(actions);
      list.appendChild(row);
      idInputs.push(idInput);
      labelInputs.push(labelInput);
      refreshRowButtons();
    }

    var ids = splitPhotoIdList(S[opts.idKey]);
    var labels = parsePhotoLabelList(S[opts.labelKey]);
    for (var i = 0; i < Math.max(ids.length, labels.length, 1); i++) {
      addRow(ids[i] || "", labels[i] || "");
    }

    var addRowWrap = el("div", "photo-id-actions");
    var addBtn = button(opts.addText, "btn btn-secondary", function () {
      addRow("", "");
      idInputs[idInputs.length - 1].focus();
    });
    addBtn.title = opts.addText;
    addBtn.setAttribute("aria-label", opts.addText);
    addBtn.disabled = !!opts.disableEditing;
    addRowWrap.appendChild(addBtn);
    f.appendChild(list);
    f.appendChild(addRowWrap);
    f.appendChild(error);

    return {
      field: f,
      error: error,
      addSelectedAlbum: function (album: ImmichAlbumOption) {
        var ids = idInputs.map(function (control) { return control.value.trim(); });
        var labels = labelInputs.map(function (control) { return control.value.trim(); });
        if (ids.some(function (id) { return id.toLowerCase() === album.id; })) return "This album is already selected.";
        var rowIndex = ids.indexOf("");
        if (rowIndex === -1) rowIndex = ids.length;
        ids[rowIndex] = album.id;
        labels[rowIndex] = album.name;
        var selectedLabels = labels.filter(function (_, index) { return !!ids[index]; });
        while (selectedLabels.length && !selectedLabels[selectedLabels.length - 1]) selectedLabels.pop();
        if (photoIdFieldTooLong(ids.filter(Boolean).join(",")) || photoLabelFieldTooLong(JSON.stringify(selectedLabels))) {
          return "The selection exceeds the device limit. Remove an album or shorten its label first.";
        }
        if (rowIndex === idInputs.length) {
          addRow(album.id, album.name);
        } else {
          idInputs[rowIndex].value = album.id;
          labelInputs[rowIndex].value = album.name;
        }
        connectFieldLabels(f);
        notify(opts.idChanges, 0);
        return "";
      },
      getIdsValue: function () {
        return idInputs.map(function (inputEl) {
          return inputEl.value.trim();
        }).filter(Boolean).join(",");
      },
      getLabelsValue: function () {
        return buildPhotoLabelList(idInputs, labelInputs);
      }
    };
  }

  __ESPFRAME_SHARED_CONTROL_CARDS__

  function makeBackupCard() {
    var backupBody = el("div");
    var backupRow = el("div", "backup-row");
    var exportBtn = el("button", "btn btn-secondary");
    exportBtn.textContent = "Export";
    exportBtn.disabled = !frameIdentityLoaded;
    exportBtn.onclick = exportConfig;
    var importBtn = el("button", "btn btn-secondary");
    importBtn.textContent = "Import";
    importBtn.onclick = importConfig;
    backupRow.appendChild(exportBtn);
    backupRow.appendChild(importBtn);
    backupBody.appendChild(backupRow);
    return makeCollapsibleCard("Backup", backupBody, true);
  }

  function makeImportSettingsCard() {
    var importBody = el("div");
    var importBtn = el("button", "btn btn-secondary btn-block");
    importBtn.textContent = "Import Settings";
    importBtn.onclick = importConfig;
    importBody.appendChild(importBtn);
    return makeCollapsibleCard("Import Settings", importBody, false);
  }

  __ESPFRAME_SHARED_CONTROL_FIELD__

  function ntpServersField() {
    var f = field("NTP Servers");
    var list = el("div", "photo-id-list");
    [
      { key: "ntp_server_1", placeholder: "0.pool.ntp.org", label: "NTP Server 1" },
      { key: "ntp_server_2", placeholder: "1.pool.ntp.org", label: "NTP Server 2" },
      { key: "ntp_server_3", placeholder: "2.pool.ntp.org", label: "NTP Server 3" }
    ].forEach(function (spec) {
      var serverInput = input("text", S[spec.key], spec.placeholder, MAX_NTP_SERVER_LENGTH);
      serverInput.setAttribute("aria-label", spec.label);
      serverInput.onchange = function () {
        saveSetting(spec.key, serverInput.value);
        serverInput.value = S[spec.key];
      };
      list.appendChild(serverInput);
    });
    f.appendChild(list);
    return f;
  }

  function input(type, value, placeholder?, maxLength?) {
    var i = document.createElement("input");
    i.type = type;
    i.value = value || "";
    if (placeholder) i.placeholder = placeholder;
    if (maxLength != null && maxLength > 0) i.maxLength = maxLength;
    return i;
  }

  function esc(s) {
    var d = document.createElement("div");
    d.textContent = s;
    return d.innerHTML;
  }

  // --- Banner ---

  var bannerTimer = null;
  function showBanner(msg, type?, durationMs?) {
    if (!els.banner) return;
    if (typeof backupImportInProgress !== "undefined" && backupImportInProgress && type !== "info") return;
    els.banner.textContent = msg;
    els.banner.className = "banner banner-" + (type || "success");
    els.banner.setAttribute("role", type === "error" ? "alert" : "status");
    els.banner.setAttribute("aria-live", type === "error" ? "assertive" : "polite");
    els.banner.style.display = "";
    clearTimeout(bannerTimer);
    bannerTimer = durationMs === 0 ? null : setTimeout(function () { els.banner.style.display = "none"; }, durationMs || 5000);
  }
