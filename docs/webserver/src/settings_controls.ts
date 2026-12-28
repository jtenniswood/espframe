  function makeSettingInfoBanner(text: string) {
    var banner = el("div", "setting-info-banner");
    banner.setAttribute("role", "note");
    var icon = el("span", "setting-info-banner-icon");
    icon.textContent = "i";
    icon.setAttribute("aria-hidden", "true");
    var message = el("span");
    message.textContent = text;
    banner.appendChild(icon);
    banner.appendChild(message);
    return banner;
  }

  function appendCards(parent, cards) {
    cards.forEach(function (card) {
      if (card) parent.appendChild(card);
    });
  }

  function settingsCardRenderers() {
    return {
      makeConnectionCard: makeConnectionCard,
      makeFrequencyCard: makeFrequencyCard,
      makeMemoriesCard: makeMemoriesCard,
      makeFiltersCard: makeFiltersCard,
      makePortraitPairingCard: makePortraitPairingCard,
      makeLayoutCard: makeLayoutCard,
      makeMetadataCard: makeMetadataCard,
      makeScreenBrightnessCard: makeScreenBrightnessCard,
      makeScreenToneCard: makeScreenToneCard,
      makeNightScheduleCard: makeNightScheduleCard,
      makeRotationCard: makeRotationCard,
      makeLanguageCard: makeLanguageCard,
      makeClockCard: makeClockCard,
      makeFirmwareCard: makeFirmwareCard,
      makeDeviceRebootCard: makeDeviceRebootCard,
      makeResetCard: makeResetCard,
      makeDeveloperCard: makeDeveloperCard,
      makeFrameNameCard: makeFrameNameCard,
      makeWifiSettingsCard: makeWifiSettingsCard,
      makeBackupCard: makeBackupCard
    };
  }

  function renderSettingsCardsForTab(tabId) {
    return renderSettingsCardEntriesForTab(tabId).map(function (entry) { return entry.element; });
  }

  function renderSettingsCardEntriesForTab(tabId) {
    var renderers = settingsCardRenderers();
    if (!Array.isArray(WEB_UI_CARDS) || !WEB_UI_CARDS.length) return [];
    return WEB_UI_CARDS.filter(function (card) {
      return card && card.tab === tabId &&
        (!nativeAdmin || window["espframeNativeCards"]?.[card.function]?.every(function (key) { return nativeSettings.has(key); }));
    }).map(function (card) {
      var renderer = renderers[card.function];
      return renderer ? { section: card.section || "", element: renderer() } : null;
    }).filter(function (entry) { return entry && entry.element; });
  }

  function appendSettingsSections(parent, entries) {
    var sections = {};
    entries.forEach(function (entry) {
      if (!entry || !entry.element) return;
      var sectionName = String(entry.section || "").trim();
      if (!sectionName) {
        parent.appendChild(entry.element);
        return;
      }
      if (!sections[sectionName]) {
        var section = el("section", "settings-section");
        var heading = document.createElement("h2");
        heading.className = "settings-section-title";
        heading.id = "settings-section-" + sectionName.toLowerCase().replace(/[^a-z0-9]+/g, "-");
        heading.textContent = sectionName;
        section.setAttribute("aria-labelledby", heading.id);
        section.appendChild(heading);
        sections[sectionName] = section;
        parent.appendChild(section);
      }
      sections[sectionName].appendChild(entry.element);
    });
  }

  function makeDiagnosticsCard() {
    const body = el("div", "fw-body");
    const badge = makeBadge(S.diagnostics_enabled);
    const tools = diagnosticTools(el, button, () => {
      switchTab("logs");
      els.logOutput.tabIndex = -1;
      els.logOutput.focus();
      window.scrollTo(0, 0);
    });
    const options = {
      label: "Enable Diagnostics",
      value: S.diagnostics_enabled,
      disabled: false,
      badge,
      async onChange(enabled: boolean) {
        options.disabled = true;
        toggle.setAttribute("aria-disabled", "true");
        tools.setEnabled(false);
        try {
          await saveSettingValues({ diagnostics_enabled: enabled });
          tools.setEnabled(enabled);
        } catch (_) {
          options.value = !enabled;
          toggle.classList.toggle("on", !enabled);
          toggle.setAttribute("aria-checked", String(!enabled));
          setBadgeActive(badge, !enabled);
          tools.setEnabled(!enabled);
          showBanner("Could not save Diagnostics. Try again.", "error");
        } finally {
          options.disabled = false;
          toggle.removeAttribute("aria-disabled");
        }
      }
    };
    const { field, toggle } = toggleSettingRow(options);
    field.style.marginBottom = "0";
    tools.setEnabled(options.value);
    body.append(field, tools.element);
    return makeCollapsibleCard("Diagnostics", body, true, badge);
  }

  function renderSettings() {
    wizardActive = false;
    app.replaceChildren();
    immichApp.replaceChildren();
    var immichWrap = el("div");
    var wrap = el("div");

    var immichCards = renderSettingsCardsForTab("immich");
    var settingsCardEntries = renderSettingsCardEntriesForTab("settings");
    if (!immichCards.length && !nativeAdmin) immichCards = [
      makeConnectionCard(),
      makeFrequencyCard(),
      makePortraitPairingCard(),
      makeMemoriesCard(),
      makeFiltersCard(),
      makeLayoutCard(),
      makeMetadataCard()
    ];
    appendCards(immichWrap, immichCards);
    immichApp.appendChild(immichWrap);

    if (!settingsCardEntries.length && !nativeAdmin) settingsCardEntries = [
      { section: "Display", element: makeScreenBrightnessCard() },
      { section: "Display", element: makeScreenToneCard() },
      { section: "Display", element: makeRotationCard() },
      { section: "Display", element: makeClockCard() },
      { section: "Sleep & Schedule", element: makeNightScheduleCard() },
      { section: "Preferences", element: makeLanguageCard() },
      { section: "Preferences", element: makeFrameNameCard() },
      { section: "System", element: makeBackupCard() },
      { section: "System", element: makeFirmwareCard() },
      { section: "System", element: makeDeviceRebootCard() },
      { section: "System", element: makeWifiSettingsCard() },
      { section: "System", element: makeResetCard() },
      { section: "System", element: makeDeveloperCard() }
    ];
    nativeAdminOnly: if (nativeAdmin && nativeSettings.has("diagnostics_enabled")) {
      const system = settingsCardEntries.findIndex(entry => entry.section === "System");
      settingsCardEntries.splice(system, 0, { section: "System", element: makeDiagnosticsCard() });
    }
    appendSettingsSections(wrap, settingsCardEntries);
    app.appendChild(wrap);
    connectFieldLabels(app);
    connectFieldLabels(immichApp);
  }
