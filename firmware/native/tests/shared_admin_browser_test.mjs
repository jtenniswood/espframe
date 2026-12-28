import { runInNewContext } from 'node:vm'
import assert from 'node:assert/strict'
import { spawn } from 'node:child_process'
import { readFile } from 'node:fs/promises'
import { createServer } from 'node:http'
import { gunzipSync } from 'node:zlib'
import { pack } from './pack_admin_fixture.mjs'

const web = '../main/web/'
const load = path => readFile(new URL(path, import.meta.url), 'utf8')
const [html, bundle, cards, css, standardCards] = await Promise.all([
  load(web + 'admin_preview.html'),
  pack('web/admin/app.js'),
  pack('web/admin_cards.js', 'web/tailscale_card.js'),
  load('../../../docs/public/webserver/style.css'),
  pack('web/admin_cards.js'),
])

const capabilities = '/espframe/api/v1/capabilities'
const configuration = '/espframe/api/v1/configuration'
const resetPath = '/espframe/api/v1/reset'
const releasePath = '/api/firmware/releases'
const wifiPath = '/api/firmware/wifi'
const offlineLabels = Object.fromEntries(await Promise.all(['fr', 'he'].map(async language => {
  const catalogue = await load('../../../product/translations/strings.' + language + '.txt')
  const prefix = 'offline_admin_'
  const labels = Object.fromEntries(catalogue.split('\n').filter(line => line.startsWith(prefix)).map(line => {
    const equals = line.indexOf('=')
    return [line.slice(prefix.length, equals), line.slice(equals + 1)]
  }))
  return [language, labels]
})))
let offlineLanguage = 'fr'
let compactOfflineReads = 0
let offlineFormatStatus = 'idle'
let needsOfflineFormat = false
let offlineFormatRequests = 0
let testedCard = false
// Drive the timers directly so stale responses can arrive after an install POST.
{
  const window = {}
  const document = { hidden: true }
  const timers = new Set()
  const pending = []
  runInNewContext(gunzipSync(standardCards).toString(), {
    window, document, AbortSignal,
    setTimeout(callback) { timers.add(callback); return callback },
    clearTimeout(callback) { timers.delete(callback) },
    fetch(path, options) {
      if (options.method === 'POST') return Promise.resolve({ ok: true })
      return new Promise(resolve => pending.push({ path, resolve }))
    },
  })
  function tick() {
    const callbacks = [...timers]
    timers.clear()
    return Promise.all(callbacks.map(callback => callback()))
  }
  const card = { isConnected: true }
  const state = { c6_available_firmware: '2.12.9' }
  const noop = () => {}
  const install = window.espframeNativeWifiFirmware(card, state, noop, noop)
  window.espframeNativeFirmware(card, state, noop, () => 0, noop)
  await tick()
  assert.equal(pending.length, 0, 'hidden tabs should skip both firmware reads')
  document.hidden = false
  const reads = tick()
  assert.deepEqual(pending.map(item => item.path), [wifiPath, releasePath])
  await install(true)
  pending[0].resolve({ ok: true, json: async () => ({ current: '2.12.8', status: 'ready' }) })
  pending[1].resolve({ ok: false })
  await reads
  assert.equal(state.c6_firmware_installing, true, 'a pre-install reply cannot report a rollback')
  assert.equal(timers.size, 2)
}

const writes = []
const deviceActions = []
const logPositions = []
let captureRequests = 0
let logExports = 0
const releaseRequests = []
const wifiRequests = []
const wifiNetworkWrites = []
const wifiNetworks = { primary_ssid: 'Home', primary_password_saved: true }
const unexpected = []
let restartPending = false
let restartsObserved = 0
let bootChecks = 0
let configurationReads = 0
let configurationBoot = 1
let configurationTag = 0
let lastConfiguration
let unchangedReads = 0
let release = { current: 'v0.1.0-preview.9', versions: [], status: 'idle', available: true }
let wifi = { current: '2.12.8', latest: '', status: 'idle' }
let wireguard = { running: false, connected: false, via_wireguard: false, restart_required: false }
let immichStatus = 'responding'
let tailscale = { state: 'off', enabled: false, immich: 'needs_url' }
let failFirstTailscaleRead = true
let tailscaleSession
const tailscaleActions = []
const snapshot = {
  api_version: 1, reset_epoch: 2, api_key_configured: true,
  secrets_configured: { wireguard_private_key: false },
  values: {
    immich_url: 'https://photos.test/api',
    conn_timeout: '10 minutes',
    immich_filter_support: 'unknown',
    photo_source: 'All Photos',
    memories_window: 'Within 2 Days',
    memories_fallback: true,
    albums_enabled: true,
    album_ids: '11111111-1111-4111-8111-111111111111',
    album_matching: 'Any selected album',
    inclusion_matching: 'Match all enabled groups',
    album_id: '',
    photo_source_mode: 'custom',
    photo_order: 'Random',
    album_order: 'Album list order',
    album_labels: '["Summer"]',
    excluded_tag_labels: '',
    portrait_pairing: true,
    portrait_pairs_only: false,
    portrait_pairing_range: 'Same Day',
    single_portrait_framing: 'Follow photo framing',
    portrait_pair_framing: 'Follow photo framing',
    portrait_pair_divider: 'Black',
    interval: '15 seconds',
    photo_orientation: 'Any', display_mode: 'Fill', transition: 'Cross Fade', transition_speed: 'Fast',
    screen_rotation: '0',
    developer_features_enabled: false,
    diagnostics_enabled: false,
    brightness_day: 90,
    brightness_night: 75,
    schedule_enabled: true, schedule_on_hour: 6, schedule_off_hour: 23, schedule_wake_timeout: 60,
    sunrise: '',
    sunset: '',
    text_shadow_level: 70,
    photo_metadata_date_enabled: true,
    photo_metadata_location_enabled: true,
    photo_metadata_location_format: 'City, Country',
    photo_metadata_album_enabled: false,
    photo_metadata_date_format: 'Date Taken',
    photo_metadata_date_taken_format: '1 January, 2026',
    show_clock: true,
    clock_format: '24 Hour',
    timezone: 'Europe/London (GMT+0)',
    ntp_server_1: 'pool.ntp.org',
    ntp_server_2: '',
    ntp_server_3: '',
    auto_update: true,
    c6_auto_update: true,
    update_frequency: 'Daily',
    frame_name: 'Living Room',
    wireguard_enabled: false,
    wireguard_endpoint: '',
    wireguard_port: 51820,
    wireguard_dns_servers: '10.0.0.1',
  },
  unavailable: ['warm_tone_override'],
}
const browserTest = String.raw`
  async function until(condition, description) {
    for (let i = 0; i < 220; ++i) {
      if (await condition()) return
      await new Promise(resolve => setTimeout(resolve, 25))
    }
    throw new Error('Timed out waiting for ' + description)
  }

  async function verify() {
    const tab = name => [...document.querySelectorAll('nav [role=tab]')].find(el => el.textContent === name)
    const card = name => [...document.querySelectorAll('.card-toggle')].find(el => el.textContent.trim() === name)
    const openCard = name => {
      const toggle = card(name)
      if (toggle.getAttribute('aria-expanded') !== 'true') toggle.click()
      return toggle.closest('.card')
    }
    const change = (control, value) => {
      control.value = value
      control.dispatchEvent(new Event('change', { bubbles: true }))
    }
    const button = (root, label) => [...root.querySelectorAll('button')].find(el => el.textContent.trim() === label)
    const setting = (root, label) => root.querySelector('[aria-label="' + label + '"]')
    const field = (root, label) => [...root.querySelectorAll('label')].find(el => el.textContent === label).control
    const savedValue = async (key, expected) => {
      const response = await fetch('/espframe/api/v1/configuration')
      return (await response.json()).values[key] === expected
    }
    if (sessionStorage.getItem('test-after-reset')) {
      await until(() => button(document, 'Connect') && card('Import Settings'), 'the shared setup wizard')
      document.querySelector('input[type="url"]').value = 'setup-photos.test'
      document.querySelector('input[type="password"]').value = 'setup-key'
      button(document, 'Connect').click()
      await until(() => button(document, 'Done'), 'the wizard to advance after the frame reconnects')
      button(document, 'Done').click()
      await until(() => card('Backup') && card('Connection'), 'the configured admin')

      const click = HTMLInputElement.prototype.click
      let metadata = { location_format: 'Country' }
      HTMLInputElement.prototype.click = function () {
        if (this.type !== 'file') return click.call(this)
        const transfer = new DataTransfer()
        transfer.items.add(new File([JSON.stringify({
          version: 3,
          connection: { immich_url: 'backup-photos.test', api_key: 'ignore-test-key' },
          photos: { single_portrait_framing: 'Follow photo framing', portrait_pair_framing: 'Fit', show_album: true, photo_order: 'Random' },
          metadata,
          frequency: { interval: '47 seconds' },
          screen: { brightness_day: 77, schedule_wake_timeout: 83, text_shadow_strength: 50 },
          firmware_updates: { wifi_auto_update: true },
        })], 'fixture.json'))
        this.files = transfer.files
        this.dispatchEvent(new Event('change'))
      }
      tab('Device').click()
      button(openCard('Backup'), 'Import').click()
      await until(() => document.body.textContent.includes('Backup restored successfully'), 'the backup restore')
      if (!await savedValue('immich_url', 'https://backup-photos.test/api') ||
          !await savedValue('photo_order', 'Random') ||
          !await savedValue('photo_metadata_location_format', 'Country') ||
          !await savedValue('single_portrait_framing', 'Follow photo framing') ||
          !await savedValue('photo_metadata_album_enabled', true) ||
          !await savedValue('portrait_pair_framing', 'Fit') || !await savedValue('c6_auto_update', true) ||
          !await savedValue('interval', '47 seconds') || !await savedValue('brightness_day', 77) ||
          !await savedValue('schedule_wake_timeout', 83) || !await savedValue('text_shadow_level', 35)) {
        throw new Error('Backup did not restore connection, playback, display and update preferences')
      }
      metadata = { location_format: ['City'], show_location: false }
      button(openCard('Backup'), 'Import').click()
      await until(() => document.body.textContent.includes('1 skipped setting'), 'invalid format warning')
      if (!await savedValue('photo_metadata_location_format', 'Country') ||
          !await savedValue('photo_metadata_location_enabled', false))
        throw new Error('A malformed format changed the saved format or blocked other caption settings')
      document.body.dataset.result = 'passed'
      return
    }
    await until(() => card('Frequency') && card('Photo Display') && card('Connection'), 'Immich cards')
    if (tab('Immich').getAttribute('aria-selected') !== 'true') throw new Error('Immich did not open first')
    if (!tab('Logs') || card('WireGuard VPN') || card('Screen Tone')) throw new Error('Incorrect controls appeared')
    const rating = () => setting(card('Filters').closest('.card'), 'Filter by Rating')
    if (rating().tabIndex !== -1) throw new Error('Rating became available before discovery')
    await until(() => rating().tabIndex === 0, 'Immich to report support for structured filters')
    const immichBadge = () => document.querySelector('#immich-connection-badge')
    await until(() => immichBadge().textContent.trim() === 'Immich', 'the connected Immich badge')
    if (immichBadge().classList.contains('disconnected') || !immichBadge().getClientRects().length)
      throw new Error('The connected Immich badge is not visible in green')
    await fetch('/test/immich-unreachable', { method: 'POST' })
    await until(() => immichBadge().textContent.trim() === 'Unable to connect', 'the unreachable Immich badge')
    if (!immichBadge().classList.contains('disconnected') ||
        getComputedStyle(immichBadge()).color !== getComputedStyle(immichBadge().querySelector('.dot')).backgroundColor)
      throw new Error('The unreachable Immich badge is not grey')

    if (card('Tailscale')) throw new Error('Tailscale appeared outside Connection')
    const tailscaleHeaderBadge = () => document.querySelector('#tailscale-connection-badge')
    const wireguardHeaderBadge = () => document.querySelector('#wireguard-connection-badge')
    const badgeHidden = badge => getComputedStyle(badge).display === 'none'
    if (!badgeHidden(tailscaleHeaderBadge()) || !badgeHidden(wireguardHeaderBadge()))
      throw new Error('An off VPN appeared in the Connection header')
    const connectionCard = openCard('Connection')
    const tailscaleSwitch = setting(connectionCard, 'Connect through Tailscale')
    const vpnSwitch = setting(connectionCard, 'Connect through WireGuard')
    const tailscale = tailscaleSwitch.closest('.wireguard')
    const tailscaleBadge = tailscale.querySelector('#tailscale-status')
    const tailscaleSettings = tailscale.querySelector('.inline-disclosure')
    const approval = tailscale.querySelector('a')
    if (approval.getClientRects().length || approval.hasAttribute('href'))
      throw new Error('The approval link was visible before enrollment')
    await until(() => tailscaleSwitch.getAttribute('aria-disabled') === 'false', 'the initial enrollment status')
    const checkBadge = (badge, connected, name = connected ? 'Connected' : 'Disconnected') => {
      if (badgeHidden(badge) || badge.textContent.trim() !== name ||
          badge.classList.contains('disconnected') === connected ||
          getComputedStyle(badge.querySelector('.dot')).backgroundColor !== getComputedStyle(badge).color)
        throw new Error('Incorrect tunnel badge for ' + name)
    }
    if (!badgeHidden(tailscaleBadge) ||
        getComputedStyle(tailscaleSettings).display !== 'none')
      throw new Error('Tailscale showed settings or a badge while off')
    const firstRow = vpnSwitch.closest('.toggle-row').getBoundingClientRect()
    const secondRow = tailscaleSwitch.closest('.toggle-row').getBoundingClientRect()
    const vpnDivider = tailscale.getBoundingClientRect().top
    if (Math.abs((vpnDivider - firstRow.bottom) - (secondRow.top - vpnDivider - 1)) > 1)
      throw new Error('The VPN rows have uneven spacing around their divider')
    tailscaleSwitch.click()
    await until(() => approval.href === 'https://login.tailscale.com/a/test-frame' && approval.getClientRects().length,
      'the Tailscale browser approval link')
    const signInHint = tailscaleSettings.querySelector('p')
    const wireguardHint = vpnSwitch.closest('.wireguard').querySelector('.inline-disclosure .field-hint')
    const signInStyle = getComputedStyle(approval)
    const usesHintStyle = element => getComputedStyle(element).fontSize === getComputedStyle(wireguardHint).fontSize &&
      getComputedStyle(element).color === getComputedStyle(wireguardHint).color
    if (!usesHintStyle(signInHint) || signInStyle.display !== 'inline-block' || signInStyle.textDecorationLine !== 'none' ||
        approval.closest('.backup-row').getBoundingClientRect().height < approval.getBoundingClientRect().height)
      throw new Error('Tailscale sign-in did not match the shared help text and button styles')
    checkBadge(tailscaleBadge, false)
    checkBadge(tailscaleHeaderBadge(), false, 'Tailscale')
    if (tailscaleSwitch.getAttribute('aria-checked') !== 'true' ||
        vpnSwitch.getAttribute('aria-disabled') !== 'true' || approval.target !== '_blank' ||
        !approval.rel.includes('noreferrer'))
      throw new Error('Enrollment did not lock WireGuard and open the approval in a separate tab')
    vpnSwitch.click()
    if (vpnSwitch.getAttribute('aria-checked') !== 'false') throw new Error('WireGuard enabled during Tailscale enrollment')
    const otherBrowser = await fetch('/espframe/api/v1/tailscale')
    if ((await otherBrowser.json()).login_url) throw new Error('Approval link leaked outside the enrollment tab')
    card('Connection').click()
    await fetch('/test/approve-tailscale', { method: 'POST' })
    await until(() => !tailscaleHeaderBadge().classList.contains('disconnected') &&
      tailscaleHeaderBadge().getClientRects().length, 'Tailscale approval in the collapsed Connection card')
    checkBadge(tailscaleHeaderBadge(), true, 'Tailscale')
    if (tailscaleHeaderBadge().parentElement !== immichBadge().parentElement)
      throw new Error('Tailscale appeared outside the Connection header badge group')
    openCard('Connection')
    checkBadge(tailscaleBadge, true)
    const [address, reachability] = tailscaleSettings.querySelectorAll('p')
    if (address.textContent !== '100.64.0.5' || reachability.textContent !== 'Immich is reachable.' ||
        !usesHintStyle(address) || !usesHintStyle(reachability) || approval.hasAttribute('href'))
      throw new Error('Tailscale did not show the connected details in the shared help text style')
    const confirm = window.confirm
    window.confirm = () => false
    tailscaleSwitch.click()
    if (tailscaleSwitch.getAttribute('aria-checked') !== 'true') throw new Error('Cancel turned the switch off')
    window.confirm = () => true
    tailscaleSwitch.click()
    await until(() => vpnSwitch.getAttribute('aria-disabled') === 'false' &&
      tailscaleSwitch.getAttribute('aria-checked') === 'false', 'Tailscale disconnect to unlock WireGuard')
    window.confirm = confirm
    const vpn = vpnSwitch.closest('.wireguard')
    if (getComputedStyle(vpn).borderTopWidth !== '1px') throw new Error('Missing WireGuard section divider')
    const tunnel = vpnSwitch.parentElement.querySelector('#wireguard-status')
    const notice = vpn.querySelector('.reset-backup-notice')
    if (!badgeHidden(tunnel) || !badgeHidden(tailscaleBadge)) throw new Error('An off switch showed a tunnel badge')
    if (vpnSwitch.getAttribute('aria-checked') !== 'false' || getComputedStyle(notice).display !== 'none')
      throw new Error('WireGuard began enabled or requested a restart before a change')
    const switchRow = vpnSwitch.closest('.toggle-row')
    if (vpn.getBoundingClientRect().bottom - switchRow.getBoundingClientRect().bottom > 1)
      throw new Error('The disabled WireGuard settings left a gap below the switch')
    const panel = vpn.querySelector('.inline-disclosure')
    const panelToggle = panel.querySelector('button')
    if (panelToggle.textContent.trim() !== 'Wireguard Vpn Settings') throw new Error('Incorrect VPN panel title')
    if (getComputedStyle(panel).display !== 'none') throw new Error('The VPN settings panel appeared while disabled')
    vpnSwitch.click()
    await until(() => getComputedStyle(notice).display !== 'none', 'restart notice after saving WireGuard')
    checkBadge(tunnel, false)
    checkBadge(wireguardHeaderBadge(), false, 'WireGuard')
    if (!badgeHidden(tailscaleHeaderBadge())) throw new Error('The disabled Tailscale badge remained visible')
    if (vpn.querySelector('.status').textContent.trim()) throw new Error('A successful WireGuard toggle displayed a save status')
    if (getComputedStyle(panel).display === 'none' || panelToggle.getAttribute('aria-expanded') !== 'false')
      throw new Error('VPN settings did not start in a collapsed panel')
    panelToggle.click()
    if (getComputedStyle(panel.querySelector('.inline-disclosure-body')).display === 'none')
      throw new Error('The VPN settings panel did not open')
    const port = [...vpn.querySelectorAll('label')].find(label => label.textContent === 'Server Port').control
    change(port, '51820')
    const serverAddress = [...vpn.querySelectorAll('label')].find(label => label.textContent === 'Server Address').control
    change(serverAddress, 'vpn.example.test')
    const dns = field(vpn, 'DNS Servers')
    if (dns.value !== '10.0.0.1') throw new Error('The saved WireGuard DNS server is missing')
    change(dns, '10.0.0.1,10.0.0.2')
    const privateKey = 'A'.repeat(43) + '='
    vpn.querySelector('input[type="password"]').value = privateKey
    button(vpn, 'Save').click()
    await until(() => vpn.querySelector('.key-mask'), 'the saved WireGuard key to be masked')
    if (vpn.querySelector('.status').textContent.trim()) throw new Error('A successful WireGuard key change displayed a save status')
    if (vpn.querySelector('input[type="password"]')) throw new Error('WireGuard key remained in the form')
    button(vpn, 'Restart now').click()
    await until(() => vpn.querySelector('#wireguard-status').textContent.includes('Connected'), 'WireGuard status after restart')
    checkBadge(tunnel, true)
    checkBadge(wireguardHeaderBadge(), true, 'WireGuard')
    if (!tunnel.title.includes('handshake')) throw new Error('WireGuard handshake age was missing')
    if (getComputedStyle(notice).display !== 'none') throw new Error('Restart notice remained after reboot')
    await until(() => tailscaleSwitch.getAttribute('aria-disabled') === 'true', 'WireGuard to block Tailscale')
    tailscaleSwitch.click()
    if (tailscaleSwitch.getAttribute('aria-checked') !== 'false') throw new Error('Tailscale enabled while WireGuard was running')
    const frequencyCard = openCard('Frequency')
    const select = frequencyCard.querySelector('select')
    if (select.value !== '15 seconds') throw new Error('Native configuration was not loaded')
    change(select, '30 seconds')
    await until(async () => {
      const response = await fetch('/espframe/api/v1/configuration')
      return (await response.json()).values.interval === '30 seconds'
    }, 'the interval save')
    change(select, 'Custom')
    const interval = field(frequencyCard, 'Exact duration (seconds)')
    if (interval.min !== '2' || interval.max !== '86400' || interval.value !== '30') throw new Error('Exact interval range is wrong')
    change(interval, '43')
    await until(() => savedValue('interval', '43 seconds'), 'the exact interval save')
    interval.blur()
    const layout = openCard('Photo Display')
    const single = field(layout, 'Single portrait framing')
    if (single.value !== 'Follow photo framing' || single.options.length !== 2 ||
        single.options[1].textContent !== 'Show full image') throw new Error('Incorrect single portrait framing options')
    change(single, 'Fit')
    await until(() => savedValue('single_portrait_framing', 'Fit'), 'single portrait framing save')
    if (field(layout, 'Display Mode').value !== 'Fill') throw new Error('Single portrait framing changed Display Mode')
    const pairing = openCard('Portrait Pairing')
    const framing = [...pairing.querySelectorAll('select')].find(control =>
      [...control.options].some(option => option.textContent === 'Fill each half'))
    if (!framing) throw new Error('Portrait fill control was missing')
    change(framing, 'Fill')
    await until(() => savedValue('portrait_pair_framing', 'Fill'), 'portrait fill save')
    const divider = [...pairing.querySelectorAll('select')].find(control =>
      [...control.options].some(option => option.value === 'White'))
    if (!divider || divider.value !== 'Black' || divider.options.length !== 2)
      throw new Error('Portrait divider did not default to Black')
    change(divider, 'White')
    await until(() => savedValue('portrait_pair_divider', 'White'), 'portrait divider save')

    const displayCard = openCard('Display')
    const locationFormat = field(displayCard, 'Location Format')
    if (locationFormat.value !== 'City, Country' || locationFormat.options.length !== 3)
      throw new Error('Incorrect location format choices or default')
    change(locationFormat, 'City')
    await until(() => savedValue('photo_metadata_location_format', 'City'), 'location format save')
    const shadow = field(displayCard, 'Text Shadow')
    const dateFormat = field(displayCard, 'Date Taken Format')
    const shadowLabel = shadow.labels[0]
    if (shadowLabel.getBoundingClientRect().top - dateFormat.getBoundingClientRect().bottom < 20)
      throw new Error('The Text Shadow label is too close to the date format control')
    if (shadow.type !== 'range' || shadow.min !== '0' || shadow.max !== '100' || shadow.value !== '70')
      throw new Error('Text shadow range or default is wrong')
    change(shadow, '0')
    await until(() => savedValue('text_shadow_level', 0), 'text shadow save')

    const memories = openCard('Memories')
    const filters = openCard('Filters')
    const memoryToggle = setting(memories, 'Show Memories Only')
    const ratingToggle = setting(filters, 'Filter by Rating')
    const photoOrder = field(filters, 'Photo Order')
    const albumOrder = field(filters, 'Album Order')
    if (photoOrder.value !== 'Random' || !albumOrder.getClientRects().length)
      throw new Error('Random photo order should keep album ordering available')
    change(photoOrder, 'Cycle through all photos')
    await until(() => savedValue('photo_order', 'Cycle through all photos'), 'photo order save')
    if (albumOrder.getClientRects().length || albumOrder.value !== 'Album list order')
      throw new Error('Cycling should hide and preserve the saved album order')
    if (ratingToggle.getAttribute('aria-disabled') === 'true') throw new Error('Structured filters were disabled')
    memoryToggle.click()
    if (!filters.classList.contains('memory-filter-disabled') || ratingToggle.getAttribute('aria-disabled') !== 'true' ||
        photoOrder.getClientRects().length) {
      throw new Error('Memories did not lock photo filters')
    }
    await until(() => savedValue('photo_source', 'Memories'), 'Memories to save')
    memoryToggle.click()
    await until(() => savedValue('photo_source', 'Custom'), 'saved filters to resume')
    if (filters.classList.contains('memory-filter-disabled')) throw new Error('Filters stayed disabled after Memories')
    if (!photoOrder.getClientRects().length || photoOrder.disabled || photoOrder.value !== 'Cycle through all photos')
      throw new Error('Photo order did not resume after Memories')
    const album = [...filters.querySelectorAll('details')].find(panel => panel.querySelector('summary').textContent === 'Included Albums')
    album.open = true
    const id = album.querySelector('input[placeholder^="Paste album UUID"]')
    const label = album.querySelector('input[placeholder="Optional label"]')
    id.value = '22222222-2222-4222-8222-222222222222'
    id.dispatchEvent(new Event('input', { bubbles: true }))
    label.value = 'Family trip'
    label.dispatchEvent(new Event('input', { bubbles: true }))
    await until(() => savedValue('album_labels', '["Family trip"]'), 'the album IDs and labels to save as a pair')
    change(field(album, 'Matching Albums'), 'All selected albums')
    await until(() => savedValue('album_matching', 'All selected albums'), 'album matching save')
    change(field(filters, 'Inclusion Groups'), 'Match any enabled group')
    await until(() => savedValue('inclusion_matching', 'Match any enabled group'), 'inclusion matching save')
    setting(filters, 'Filter by Date').click()
    change(field(filters, 'From'), '0096-02-29')
    await until(() => savedValue('date_from', '0096-02-29'), 'the date range to save')

    const presets = () => button(openCard('Filters'), 'Photo source presets').closest('.inline-disclosure')
    button(filters, 'Photo source presets').click()
    change(field(presets(), 'Photo source'), 'album')
    field(presets(), 'Immich album link or ID').value = 'https://photos.test/albums/AAAAAAAA-AAAA-4AAA-8AAA-AAAAAAAAAAAA'
    button(presets(), 'Save photo source').click()
    await until(async () => !button(presets(), 'Save photo source').disabled && await savedValue('photo_source_mode', 'album'),
      'the standalone album source')
    if (!await savedValue('album_id', 'aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa')) throw new Error('The album link did not save as an ID')
    change(field(presets(), 'Photo source'), 'custom')
    button(presets(), 'Save photo source').click()
    await until(() => savedValue('photo_source_mode', 'custom'), 'the custom source to resume')
    const connection = openCard('Connection')
    const url = connection.querySelector('input[type="url"]')
    change(url, 'new-photos.test')
    await until(() => connection.querySelector('#conn-status').textContent.trim() === 'URL saved', 'URL save and reconnect')
    if (url.value !== 'https://new-photos.test/api') throw new Error('Immich URL was not normalized')
    const immichKey = [...connection.querySelectorAll('label')].find(label => label.textContent === 'API Key').closest('.field')
    button(immichKey, 'Change').click()
    immichKey.querySelector('.input-group input').value = 'replacement-test-key'
    button(immichKey, 'Save').click()
    await until(() => immichKey.querySelector('.key-mask'), 'API key confirmation')
    if (immichKey.querySelector('.input-group input')) throw new Error('Saved secret remained in the form')
    tab('Device').click()
    if (tab('Device').getAttribute('aria-selected') !== 'true' ||
        !document.querySelector('#sp-settings.active') || !card('Rotation') || !card('Screen Brightness'))
      throw new Error('Device tab did not use the shared shell')
    if (document.querySelector('a[href="/settings"]') || document.body.textContent.includes('Photo sources & device tools'))
      throw new Error('Obsolete device-tools link is still visible')
    const brightness = openCard('Screen Brightness').querySelector('input[type="range"]')
    if (brightness.value !== '90') throw new Error('Brightness preference was not loaded')
    if (document.querySelector('#sun-info').style.display !== 'none') throw new Error('Solar times appeared before clock sync')
    change(brightness, '87')
    const schedule = openCard('Night Schedule')
    change(field(schedule, 'When Woken, Idle Time To Screen Off'), 'Custom')
    const wake = field(schedule, 'Exact duration (seconds)')
    if (wake.min !== '10' || wake.max !== '3600' || wake.value !== '60') throw new Error('Exact wake duration range is wrong')
    change(wake, '73')
    await until(() => savedValue('schedule_wake_timeout', 73), 'the exact wake timeout save')
    wake.blur()

    const firmware = openCard('Firmware')
    const disclosures = [...firmware.querySelectorAll('.inline-disclosure-button')]
    const disclosure = name => disclosures.find(el => el.firstChild.textContent === name)
    if (disclosure('Upload firmware file') || firmware.querySelector('input[type="file"]')) {
      throw new Error('Manual firmware upload is still available')
    }
    disclosure('WiFi firmware').click()
    const wifiFirmware = disclosure('WiFi firmware').closest('.inline-disclosure')
    const wifiToggle = wifiFirmware.querySelector('[role="switch"]')
    if (wifiToggle.getAttribute('aria-checked') !== 'true') throw new Error('WiFi auto-update preference was not loaded')
    wifiToggle.click()
    await until(() => savedValue('c6_auto_update', false), 'WiFi auto-update preference save')
    await until(() => wifiFirmware.textContent.includes('2.12.8'), 'current WiFi firmware')
    button(wifiFirmware, 'Check for Update').click()
    await until(() => button(wifiFirmware, 'Update WiFi Firmware'), 'WiFi firmware availability')
    button(wifiFirmware, 'Update WiFi Firmware').click()
    await until(() => document.body.textContent.includes('WiFi firmware update complete.'), 'verified WiFi firmware')
    disclosure('Auto updates').click()
    const automation = disclosure('Auto updates').closest('.inline-disclosure')
    const toggle = automation.querySelector('[role="switch"]')
    if (toggle.getAttribute('aria-checked') !== 'true') throw new Error('Auto-update preference was not loaded')
    change(automation.querySelector('select'), 'Weekly')
    toggle.click()

    disclosure('Firmware updates').click()
    const updates = disclosure('Firmware updates').closest('.inline-disclosure')
    await until(() => button(updates, 'Check for Update')?.disabled === false, 'the initial release check')
    button(updates, 'Check for Update').click()
    await until(() => button(updates, 'Install Update')?.disabled === false, 'an available update')
    if (!updates.textContent.includes('v0.1.0-preview.9') || !updates.textContent.includes('v0.1.0-preview.10')) {
      throw new Error('Current or available version was missing')
    }
    const previous = disclosure('Previous firmware').closest('.inline-disclosure')
    if (previous.style.display === 'none' || previous.querySelector('select').value !== 'v0.1.0-preview.8') {
      throw new Error('Previous release was unavailable')
    }
    button(updates, 'Install Update').click()
    await until(() => document.body.textContent.includes('Firmware update complete.'), 'a verified firmware reboot')
    let downgrading = false
    window.confirm = message => {
      downgrading = message.includes('v0.1.0-preview.8')
      return downgrading
    }
    disclosure('Previous firmware').click()
    change(previous.querySelector('select'), 'v0.1.0-preview.8')
    button(previous, 'Install').click()
    if (!downgrading) throw new Error('Installing an older release did not ask for confirmation')
    await until(() => updates.textContent.includes('Current version v0.1.0-preview.8'), 'the older release')
    await fetch('/test/stable-release')
    await until(() => updates.textContent.includes('Current version v2.0.0'), 'the stable release')
    button(updates, 'Check for Update').click()
    await until(() => updates.textContent.includes('Firmware is up to date.'), 'a successful stable update check')
    if (!updates.textContent.includes('Available version v2.0.0') ||
        button(updates, 'Install Update') || previous.querySelector('select').value !== 'v1.18.0') {
      throw new Error('The stable Firmware card did not show the latest and previous stable versions')
    }
    await until(async () => {
      const response = await fetch('/espframe/api/v1/configuration')
      const { values } = await response.json()
      return values.brightness_day === 87 && values.auto_update === false && values.update_frequency === 'Weekly'
    }, 'brightness and update preference saves')
    if (!document.querySelector('a.sp-tab-docs')) throw new Error('Shared Docs link is missing')
    const diagnostics = () => openCard('Diagnostics')
    const enable = () => setting(diagnostics(), 'Enable Diagnostics')
    const capture = () => button(diagnostics(), 'Capture current frame')
    const visible = element => !!element?.getClientRects().length
    if (card('Diagnostics')?.closest('.settings-section')?.querySelector('.settings-section-title')?.textContent !== 'System' ||
        enable()?.getAttribute('aria-checked') !== 'false' || visible(capture()) || visible(button(diagnostics(), 'Export device logs')))
      throw new Error('Diagnostics must start disabled in System')
    enable().click()
    await until(async () => await savedValue('diagnostics_enabled', true) && visible(capture()), 'enabling diagnostics')
    button(diagnostics(), 'View live logs').click()
    if (tab('Logs').getAttribute('aria-selected') !== 'true') throw new Error('Live logs did not open the Logs tab')
    const log = document.querySelector('.sp-log-output')
    await until(() => log.querySelector('.sp-log-info')?.textContent.includes('Player ready'), 'the startup log')
    await until(() => log.querySelector('.sp-log-warn')?.textContent.includes('Preview unavailable'), 'the live warning')
    button(document.querySelector('#sp-logs'), 'Clear').click()
    if (log.children.length !== 0) throw new Error('Clearing logs left the previous lines visible')
    await until(() => log.textContent.includes('Wi-Fi connected'), 'the log after clearing')
    await until(() => log.textContent.includes('Frame restarted'), 'the log stream after reboot')
    if (log.children.length !== 2 || log.textContent.includes('Preview unavailable')) throw new Error('Old logs were replayed')
    tab('Device').click()

    const preview = () => diagnostics().querySelector('img[src]')
    const download = () => diagnostics().querySelector('a[download][href]')
    const diagnosticStatus = () => diagnostics().querySelector('[role="status"]')?.textContent.trim()
    capture().click()
    await until(() => diagnosticStatus()?.includes('Wake the frame'), 'guidance for a sleeping display')
    capture().click()
    await until(() => !capture().disabled && diagnosticStatus() && !diagnosticStatus().includes('Wake the frame'),
      'an error for an incomplete frame')
    if (preview() || download()) throw new Error('An invalid frame produced a capture')
    capture().click()
    await until(() => preview()?.naturalWidth && visible(download()), 'the captured screen')
    const image = preview()
    if (!visible(image) || image.naturalWidth !== 800 || image.naturalHeight !== 1280 ||
        !image.src.startsWith('data:image/png;') || download().href !== image.src ||
        download().download !== 'espframe-screen.png' || download().textContent.trim() !== 'Download capture')
      throw new Error('The preview and download must use the same native-resolution PNG')
    const context = document.createElement('canvas').getContext('2d')
    context.drawImage(image, 0, 0)
    if (context.getImageData(0, 0, 3, 1).data.join() !== '255,0,0,255,0,255,0,255,0,0,255,255')
      throw new Error('The screen preview did not preserve RGB565 pixel order and colours')

    let exported, filename
    const createObjectURL = URL.createObjectURL.bind(URL)
    URL.createObjectURL = blob => {
      exported = blob.text()
      return createObjectURL(blob)
    }
    const click = HTMLAnchorElement.prototype.click
    HTMLAnchorElement.prototype.click = function () {
      if (this.download) filename = this.download
      else click.call(this)
    }
    button(diagnostics(), 'Export device logs').click()
    await until(() => diagnosticStatus()?.includes('No new log entries'), 'an empty diagnostics log notice')
    if (filename) throw new Error('An empty log produced a download')
    button(diagnostics(), 'Export device logs').click()
    await until(() => filename, 'the device log download')
    if (filename !== 'espframe-device-logs.txt' || await exported !== 'Player ready\nPreview unavailable\n')
      throw new Error('The diagnostics log download had the wrong filename or contents')
    exported = undefined

    const exportButton = button(openCard('Backup'), 'Export')
    await until(() => !exportButton.disabled, 'backup export')
    exportButton.click()
    await until(() => exported, 'the exported backup')
    const backup = JSON.parse(await exported)
    if (backup.version !== 3 || backup.photos.single_portrait_framing !== 'Fit' || backup.photos.portrait_pair_framing !== 'Fill' ||
        backup.photos.show_album !== false ||
        backup.photos.photo_order !== 'Cycle through all photos' || backup.photos.album_order !== 'Album list order' ||
        backup.photos.portrait_pair_divider !== 'White' || backup.screen.text_shadow_level !== 0 ||
        JSON.stringify(backup).includes('"diagnostics_enabled"') ||
        backup.metadata.show_location !== true || backup.metadata.location_format !== 'City' ||
        backup.connection.api_key !== undefined || backup.wireguard !== undefined ||
        JSON.stringify(backup).includes('10.0.0.1') ||
        backup.firmware_updates.wifi_auto_update !== false || backup.frequency.interval !== '43 seconds' ||
        backup.screen.brightness_day !== 87 || backup.screen.schedule_wake_timeout !== 73) {
      throw new Error('Backup included a secret or lost a native setting')
    }
    enable().click()
    await until(async () => await savedValue('diagnostics_enabled', false) && !visible(capture()), 'disabling diagnostics')
    if (preview() || download()) throw new Error('Disabling diagnostics left a photo in the page')
    tab('Immich').click()
    const frequency = openCard('Frequency')
    const liveSelect = frequency.querySelector('select')
    const albumPanel = [...openCard('Filters').querySelectorAll('details')].find(panel =>
      panel.querySelector('summary').textContent === 'Included Albums')
    albumPanel.open = true
    const draft = [...openCard('Connection').querySelectorAll('label')].find(label => label.textContent === 'Server Address').control
    draft.focus()
    draft.value = 'unsaved.example.test'
    await fetch('/test/remote-settings', { method: 'POST' })
    await new Promise(resolve => setTimeout(resolve, 2200))
    if (document.activeElement !== draft || draft.value !== 'unsaved.example.test' || liveSelect.value !== 'Custom') {
      throw new Error('A remote change interrupted an active edit')
    }
    draft.blur()
    await until(() => card('Frequency').closest('.card').querySelector('select').value === '15 seconds', 'a remote settings change')
    if (card('Frequency').getAttribute('aria-expanded') !== 'true' ||
        ![...card('Filters').closest('.card').querySelectorAll('details')].some(panel =>
          panel.open && panel.querySelector('summary').textContent === 'Included Albums')) {
      throw new Error('Live settings refresh closed an open panel')
    }
    await until(() => document.title.includes('Hallway'), 'the remote frame name after restart')
    const banner = document.querySelector('.banner')
    const originalFetch = window.fetch
    const originalConfirm = window.confirm
    window.confirm = () => true
    for (const failure of ['offline', 'timeout', 'truncated', 'rejected']) {
      let attempts = 0
      let wireguardStatusRead = false
      window.fetch = async (path, options) => {
        if (path === '/espframe/api/v1/wireguard') {
          const response = await originalFetch(path, options)
          wireguardStatusRead = response.ok && (await response.clone().json()).via_wireguard === true
          return response
        }
        if (path !== '/espframe/api/v1/configuration' || options?.method !== 'POST') return originalFetch(path, options)
        ++attempts
        if (failure === 'rejected') return new Response('{}', { status: 422 })
        if (failure === 'truncated') return new Response('{"status":')
        if (failure === 'timeout') throw new DOMException('Timeout', 'AbortError')
        throw new TypeError('Network error')
      }
      const control = setting(openCard('Connection'), 'Connect through WireGuard')
      await until(() => wireguardStatusRead &&
        control.closest('.wireguard').querySelector('#wireguard-status').textContent.includes('Connected'),
        'WireGuard status before ' + failure)
      banner.textContent = ''
      control.click()
      const rejected = failure === 'rejected'
      await until(() => banner.textContent.includes(rejected ? 'Failed to save setting' : 'Check WireGuard in Settings over Wi-Fi'),
        'disconnect feedback for ' + failure)
      if (setting(openCard('Connection'), 'Connect through WireGuard').getAttribute('aria-checked') !== 'true')
        throw new Error('Unconfirmed disconnect did not restore the switch after ' + failure)
      if (attempts !== 1 || banner.getAttribute('role') !== (rejected ? 'alert' : 'status'))
        throw new Error('Incorrect disconnect handling for ' + failure)
    }
    window.fetch = originalFetch
    window.confirm = originalConfirm
    const liveVpnSwitch = setting(openCard('Connection'), 'Connect through WireGuard')
    const liveVpn = liveVpnSwitch.closest('.wireguard')
    const liveBadge = liveVpn.querySelector('#wireguard-status')
    const liveNotice = liveVpn.querySelector('.reset-backup-notice')
    await until(() => liveBadge.textContent.includes('Connected'), 'the connected WireGuard badge')
    let disconnectPrompts = 0
    window.confirm = message => {
      if (!message.includes('Turn off WireGuard?')) throw new Error('Unexpected disconnect prompt')
      return ++disconnectPrompts === 2
    }
    liveVpnSwitch.dispatchEvent(new KeyboardEvent('keydown', { key: 'Enter' }))
    if (disconnectPrompts !== 1 || liveVpnSwitch.getAttribute('aria-checked') !== 'true' ||
        badgeHidden(liveBadge) || !await savedValue('wireguard_enabled', true))
      throw new Error('Canceling a remote disconnect must leave WireGuard enabled')
    liveVpnSwitch.click()
    if (disconnectPrompts !== 2) throw new Error('Remote disconnect skipped confirmation')
    window.confirm = confirm
    await until(async () => await savedValue('wireguard_enabled', false) &&
      badgeHidden(liveBadge) && badgeHidden(wireguardHeaderBadge()) && getComputedStyle(liveNotice).display === 'none',
      'the tunnel to disconnect and the restart notice to clear')
    await until(() => banner.textContent.includes('WireGuard is off') && banner.getAttribute('role') === 'status',
      'Wi-Fi reconnection guidance after an acknowledged disconnect')
    const afterWireguard = setting(openCard('Connection'), 'Connect through Tailscale')
    await until(() => afterWireguard.getAttribute('aria-disabled') === 'false', 'live WireGuard disconnect to unlock Tailscale')
    afterWireguard.click()
    await until(() => afterWireguard.getAttribute('aria-checked') === 'true', 'Tailscale to start without a reboot')
    if (liveVpnSwitch.getAttribute('aria-disabled') !== 'true') throw new Error('WireGuard remained available during Tailscale enrollment')
    afterWireguard.click()
    await until(() => liveVpnSwitch.getAttribute('aria-disabled') === 'false', 'Tailscale to release the WireGuard switch')
    liveVpnSwitch.click()
    await until(async () => await savedValue('wireguard_enabled', true) &&
      getComputedStyle(liveNotice).display !== 'none' && liveBadge.textContent.trim() === 'Disconnected',
      'reenabling WireGuard to request a restart')
    await until(() => afterWireguard.getAttribute('aria-disabled') === 'true',
      'a saved WireGuard selection to block Tailscale before restart')
    liveVpnSwitch.click()
    await until(async () => await savedValue('wireguard_enabled', false) &&
      getComputedStyle(liveNotice).display === 'none', 'canceling the pending tunnel enable')
    tab('Device').click()
    if (!document.querySelector('#sun-info').textContent.includes('Sunrise: 6:30 AM') ||
        !document.querySelector('#sun-info').textContent.includes('Sunset: 7:05 PM')) {
      throw new Error('The device brightness card did not display the frame’s daylight times')
    }
    const rotation = () => card('Rotation').closest('.card').querySelector('select')
    const angles = () => [...rotation().options].map(option => option.value).sort().join(',')
    if (angles() !== '0,180') throw new Error('Portrait rotations were visible before Developer Features was enabled')
    setting(openCard('Developer'), 'Enable in-development features').click()
    await until(async () => await savedValue('developer_features_enabled', true) && angles() === '0,180,270,90',
      'the developer portrait orientations')
    openCard('Developer')
    await until(() => Array.from(document.querySelectorAll('h4')).some(heading =>
      heading.textContent === 'Photos hors ligne' && heading.parentElement.lang === 'fr'),
      'the translated offline photo controls')
    const frenchProgress = document.querySelector('[lang="fr"] progress')
    if (frenchProgress.value !== 3 || frenchProgress.max !== 40 ||
        !frenchProgress.previousElementSibling.textContent.includes('Téléchargées : 2')) {
      throw new Error('The offline progress and status did not use the selected language')
    }
    if (!frenchProgress.parentElement.textContent.includes('2 min') ||
        !frenchProgress.parentElement.textContent.includes('Capacité estimée') ||
        !frenchProgress.parentElement.textContent.includes('FAT32'))
      throw new Error('Missing sync ETA or storage overview')
    await fetch('/test/offline-format/setup', { method: 'POST' })
    const offlinePanel = frenchProgress.parentElement
    const management = offlinePanel.querySelector('details')
    if (management.open) throw new Error('Destructive actions should be collapsed')
    management.querySelector('summary').click()
    const format = button(offlinePanel, 'Formater la carte SD')
    await until(() => offlinePanel.querySelector('input[type=checkbox]').checked === false && !format.disabled,
      'formatting to be available for an unmounted card with caching off')
    button(management, 'Tester la carte SD').click()
    await until(() => management.textContent.includes('321 KiB/s') && !format.disabled, 'verified test speeds')
    const confirmBeforeFormat = window.confirm
    let confirmed = false
    let prompt = ''
    window.confirm = (message) => { prompt = message; return confirmed }
    try {
      format.click()
      if (!prompt.includes('efface tous les fichiers') || !prompt.includes('32 GiB') || !prompt.includes('Libre') || await (await fetch('/test/offline-format/requests')).json() !== 0)
        throw new Error('SD formatting must explain the data loss and respect cancellation')
      confirmed = true
      format.click()
      await until(() => format.disabled && offlinePanel.querySelector('[role=status]').textContent.includes('Formatage'),
        'the format request to be pending')
      format.click()
      if (await (await fetch('/test/offline-format/requests')).json() !== 1)
        throw new Error('SD formatting allowed a second request while one was running')
      await fetch('/test/offline-format/complete', { method: 'POST' })
      await until(() => !format.disabled && offlinePanel.querySelector('[role=status]').textContent.includes('Carte SD formatée.'),
        'SD format success')
      format.click()
      await until(() => format.disabled && offlinePanel.querySelector('[role=status]').textContent.includes('Formatage'),
        'another format to be in progress')
      await fetch('/test/offline-format/failed', { method: 'POST' })
      await until(() => format.disabled && offlinePanel.querySelector('[role=status]').textContent.includes('Impossible de formater'),
        'SD format failure')
    } finally {
      window.confirm = confirmBeforeFormat
    }
    await fetch('/test/offline-language', { method: 'POST' })
    await until(() => document.querySelector('[lang="he"][dir="rtl"] h4')?.textContent === 'תמונות במצב לא מקוון',
      'new Hebrew labels after French status-only polls')
    change(rotation(), '90')
    await until(async () => await savedValue('screen_rotation', '90') && await savedValue('portrait_pairing', false),
      'portrait rotation to turn portrait pairing off')
    setting(openCard('Developer'), 'Enable in-development features').click()
    await until(async () => await savedValue('developer_features_enabled', false) && await savedValue('screen_rotation', '0') &&
      angles() === '0,180' && rotation().value === '0', 'disabling developer mode to restore the landscape orientation')
    tab('Immich').click()
    setting(openCard('Display'), 'Show Clock').click()
    await until(() => savedValue('show_clock', false), 'showing and hiding the clock')
    setting(openCard('Display'), 'Album').click()
    await until(() => savedValue('photo_metadata_album_enabled', true), 'showing album names')
    tab('Device').click()
    const clock = openCard('Clock')
    const zone = 'Asia/Tokyo (GMT+9)'
    change(clock.querySelector('option[value="' + zone + '"]').closest('select'), zone)
    await until(() => savedValue('timezone', zone), 'the saved timezone')
    button(clock, 'Advanced').click()
    change(setting(clock, 'NTP Server 2'), 'time.example.test')
    await until(() => savedValue('ntp_server_2', 'time.example.test'), 'the saved NTP server')
    await until(() => document.querySelector('#wifi-network'), 'the Wi-Fi settings card')
    const wifiSettings = openCard('Wi-Fi')
    if (wifiSettings.closest('.settings-section')?.querySelector('.settings-section-title')?.textContent !== 'System' ||
        wifiSettings.nextElementSibling?.querySelector('.card-toggle')?.textContent !== 'Factory Reset')
      throw new Error('Wi-Fi must appear immediately above Factory Reset in System')
    if (wifiSettings.querySelector('#wifi-profile')) throw new Error('The Wi-Fi card should edit one network')
    const ssid = wifiSettings.querySelector('#wifi-ssid')
    const password = wifiSettings.querySelector('#wifi-password')
    if (ssid.value !== 'Home' || password.value !== '••••••••') throw new Error('Wi-Fi settings must mask saved passwords')
    const nearby = wifiSettings.querySelector('#wifi-network')
    const family = () => [...nearby.options].find(option => option.textContent === 'Family & friends')
    await until(() => family(), 'the list of nearby networks')
    change(nearby, family().value)
    password.value = 'fixture password+'
    password.dispatchEvent(new Event('input'))
    button(wifiSettings, 'Save network').click()
    await until(() => password.value === '••••••••' && ssid.value === 'Family & friends', 'the saved Wi-Fi network')
    const reboot = button(openCard('Device Reboot'), 'Reboot Screen')
    reboot.click()
    await until(() => !reboot.disabled, 'the reboot action')
    const reset = openCard('Factory Reset')
    const partial = reset.querySelector('.reset-action-panel button')
    const complete = reset.querySelector('.reset-action-danger button')
    complete.click()
    await until(() => document.querySelector('.reset-confirm-dialog'), 'factory reset confirmation')
    const dialog = document.querySelector('.reset-confirm-dialog')
    if (!button(dialog, 'Complete reset').disabled) throw new Error('Factory reset needs explicit confirmation')
    button(dialog, 'Cancel').click()
    sessionStorage.setItem('test-after-reset', 'true')
    partial.click()
    await until(() => document.querySelector('.reset-confirm-dialog'), 'partial reset confirmation')
    button(document.querySelector('.reset-confirm-dialog'), 'Partial reset').click()
  }
  verify().catch(error => { document.body.dataset.result = error.message })
`
const server = createServer(async (req, res) => {
  const send = (body, type) => res.writeHead(200, { 'content-type': type }).end(body)
  const json = body => send(JSON.stringify(body), 'application/json')
  const route = new URL(req.url, 'http://localhost')
  switch (route.pathname) {
    case '/':
      res.setHeader('content-security-policy', "default-src 'self'; img-src 'self' data:; frame-ancestors 'none'; form-action 'none'")
      return send(html.replace('</body>', '<script defer src="/verify.js"></script></body>'), 'text/html')
    case '/espframe/admin.js':
    case '/espframe/admin-cards.js':
      res.setHeader('Content-Encoding', 'gzip')
      return send(route.pathname === '/espframe/admin.js' ? bundle : cards, 'text/javascript')
    case '/verify.js':
      return send(browserTest, 'text/javascript')
    case '/espframe/style.css':
      return send(css, 'text/css')
    case capabilities:
      return json({
        contract_version: 2, api_version: 1, configuration_path: configuration, reset_path: resetPath, update_mode: 'atomic',
        configuration_available: true, configuration_read: true, configuration_write: true, legacy_entity_api: false,
      })
    case configuration:
      if (req.method === 'POST') {
        const chunks = []
        for await (const chunk of req) chunks.push(chunk)
        const update = JSON.parse(new URLSearchParams(Buffer.concat(chunks).toString()).get('configuration'))
        writes.push(update)
        const { api_key, wireguard_private_key, ...values } = update.values
        const wasConfigured = snapshot.api_key_configured && Boolean(snapshot.values.immich_url)
        Object.assign(snapshot.values, values)
        if (values.photo_source_mode) {
          snapshot.values.photo_source = { album: 'Album', custom: 'Custom' }[values.photo_source_mode]
        } else if (values.photo_source) {
          snapshot.values.photo_source_mode = { Memories: 'memories', Custom: 'custom' }[values.photo_source]
        }
        if (['90', '270'].includes(snapshot.values.screen_rotation)) {
          if (snapshot.values.developer_features_enabled) snapshot.values.portrait_pairing = false
          else snapshot.values.screen_rotation = '0'
        }
        if (api_key) snapshot.api_key_configured = true
        if (wireguard_private_key !== undefined) snapshot.secrets_configured.wireguard_private_key = !!wireguard_private_key
        if (values.wireguard_enabled === false) {
          wireguard = { running: false, connected: false, via_wireguard: false, restart_required: false }
        } else if (Object.keys(update.values).some(key => key.startsWith('wireguard_'))) {
          wireguard.restart_required = true
        }
        restartPending = !wasConfigured && !!(api_key || values.immich_url)
        return json({ api_version: 1, status: 'accepted', restart_required: restartPending })
      }
      if (restartPending) {
        restartPending = false
        ++restartsObserved
        return res.writeHead(503).end()
      }
      if (++configurationReads > 1) snapshot.values.immich_filter_support = 'structured'
      const payload = JSON.stringify(snapshot)
      if (payload !== lastConfiguration) {
        lastConfiguration = payload
        ++configurationTag
      }
      const etag = 'W/"' + configurationBoot + '-' + configurationTag + '"'
      res.setHeader('etag', etag)
      if (req.headers['if-none-match'] === etag) {
        ++unchangedReads
        return res.writeHead(304).end()
      }
      return send(payload, 'application/json')
    case '/test/remote-settings':
      assert.equal(req.method, 'POST')
      snapshot.values.interval = '15 seconds'
      snapshot.values.frame_name = 'Hallway'
      snapshot.values.sunrise = '6:30 AM'
      snapshot.values.sunset = '7:05 PM'
      ++configurationBoot
      return res.writeHead(204).end()
    case '/espframe/api/v1/reboot':
      assert.equal(req.method, 'POST')
      assert.equal(req.headers.origin, 'http://' + req.headers.host)
      deviceActions.push('reboot')
      if (snapshot.values.wireguard_enabled && snapshot.secrets_configured.wireguard_private_key) {
        wireguard = { running: true, connected: true, via_wireguard: true, handshake_age: 5, restart_required: false }
      }
      return json({ status: 'accepted', restart_required: true })
    case '/espframe/api/v1/status':
      return json({ api_version: 1, immich: immichStatus })
    case '/espframe/api/v1/offline-photos':
      if (req.method === 'POST') {
        const chunks = []
        for await (const chunk of req) chunks.push(chunk)
        assert.equal(req.headers.origin, 'http://' + req.headers.host)
        const command = Buffer.concat(chunks).toString()
        if (command === 'test') {
          testedCard = true
          return res.writeHead(202).end()
        }
        assert.equal(command, 'format:5678')
        ++offlineFormatRequests
        offlineFormatStatus = 'formatting'
        return res.writeHead(202).end()
      }
      assert.equal(req.method, 'GET')
      const hasLabels = req.headers['x-espframe-offline-labels'] === offlineLanguage
      if (hasLabels) ++compactOfflineReads
      return json({
        language: offlineLanguage, labels: hasLabels ? undefined : offlineLabels[offlineLanguage],
        format_status: offlineFormatStatus,
        card_state: offlineFormatStatus === 'failed' ? 'changed' : 'ready',
        card_action: offlineFormatStatus !== 'idle' ? 'format' : testedCard ? 'test' : 'probe',
        format_token: offlineFormatStatus === 'failed' ? '' : testedCard ? '5678' : '1234',
        card_capacity_mib: 32768, filesystem: 'FAT32', eta_seconds: 95,
        read_kib_s: testedCard ? 321 : 0, write_kib_s: testedCard ? 123 : 0,
        enabled: !needsOfflineFormat, source_selected: !needsOfflineFormat,
        card_mounted: !needsOfflineFormat, syncing: !needsOfflineFormat,
        album_id: '', limit_gib: 4, frequency: 2, minute: 120, prefer_screen_off: true,
        cached_photos: 6, cached_mib: 2, downloaded_photos: 2, skipped_photos: 1,
        processed_photos: 3, estimated_photos: 40, estimated_download_kib: 5120,
        card_total_mib: 32768, card_free_mib: 16384,
      })
    case '/test/offline-format/setup':
      assert.equal(req.method, 'POST')
      needsOfflineFormat = true
      return res.writeHead(204).end()
    case '/test/offline-format/requests':
      return json(offlineFormatRequests)
    case '/test/offline-format/complete':
    case '/test/offline-format/failed':
      assert.equal(req.method, 'POST')
      offlineFormatStatus = req.url.endsWith('/complete') ? 'complete' : 'failed'
      return res.writeHead(204).end()
    case '/test/offline-language':
      assert.equal(req.method, 'POST')
      assert.ok(compactOfflineReads > 0, 'progress polls should reuse the French labels')
      offlineLanguage = 'he'
      return res.writeHead(204).end()
    case '/test/immich-unreachable':
      immichStatus = 'unreachable'
      return res.writeHead(204).end()
    case '/espframe/api/v1/wireguard':
      return json(wireguard)
    case '/espframe/api/v1/tailscale':
      if (req.method === 'POST') {
        const chunks = []
        for await (const chunk of req) chunks.push(chunk)
        const action = Buffer.concat(chunks).toString()
        const session = req.headers['x-espframe-enrollment']
        if (!/^[0-9a-f]{32}$/.test(session)) return res.writeHead(400).end()
        if (wireguard.running || snapshot.values.wireguard_enabled) return res.writeHead(409).end()
        tailscaleActions.push(action)
        tailscaleSession = action === 'connect' ? session : undefined
        tailscale = action === 'connect' ?
          { state: 'needs_login', enabled: true, immich: 'needs_url' } : { state: 'off', enabled: false, immich: 'needs_url' }
        return res.writeHead(202).end()
      }
      if (failFirstTailscaleRead) {
        failFirstTailscaleRead = false
        return res.writeHead(503).end()
      }
      if (wireguard.running) return json({ state: 'wireguard', enabled: false })
      return json(tailscale.state === 'needs_login' && req.headers['x-espframe-enrollment'] === tailscaleSession ?
        { ...tailscale, login_url: 'https://login.tailscale.com/a/test-frame' } : tailscale)
    case '/test/approve-tailscale':
      tailscale = { state: 'connected', enabled: true, immich: 'reachable', address: '100.64.0.5' }
      return res.writeHead(204).end()
    case '/espframe/api/v1/diagnostics/frame': {
      assert.equal(req.method, 'GET')
      assert.equal(snapshot.values.diagnostics_enabled, true)
      if (++captureRequests === 1)
        return res.writeHead(409, { 'content-type': 'text/plain; charset=utf-8' }).end('Wake the frame to capture the screen.')
      res.setHeader('X-Frame-Geometry', '800,1280')
      const pixels = Buffer.alloc(captureRequests === 2 ? 6 : 800 * 1280 * 2)
      pixels.writeUInt16LE(0xf800, 0)
      pixels.writeUInt16LE(0x07e0, 2)
      pixels.writeUInt16LE(0x001f, 4)
      return send(pixels, 'application/octet-stream')
    }
    case '/espframe/api/v1/diagnostics/logs':
      assert.equal(req.method, 'GET')
      assert.equal(snapshot.values.diagnostics_enabled, true)
      if (++logExports === 1)
        return res.writeHead(409, { 'content-type': 'text/plain; charset=utf-8' }).end('No new log entries yet.')
      return send('Player ready\nPreview unavailable\n', 'text/plain; charset=utf-8')
    case '/espframe/api/v1/logs': {
      const after = Number(route.searchParams.get('after'))
      logPositions.push(after)
      if (logPositions.length === 2) return res.writeHead(503).end()
      if (logPositions.length >= 5) {
        return json({ boot: 8, lines: after ? [] : [{ id: 1, level: 3, message: 'Frame restarted' }], more: false })
      }
      const messages = ['Player ready', 'Preview unavailable', 'Wi-Fi connected']
      return json({ boot: 7, lines: [{ id: after + 1, level: after === 1 ? 2 : 3, message: messages[after] }], more: false })
    }
    case resetPath:
      if (req.method === 'POST') {
        const chunks = []
        for await (const chunk of req) chunks.push(chunk)
        const mode = new URLSearchParams(Buffer.concat(chunks).toString()).get('mode')
        deviceActions.push(mode)
        snapshot.values.immich_url = ''
        snapshot.api_key_configured = false
        ++snapshot.reset_epoch
        return json({ status: 'accepted', restart_required: true })
      }
      return json({ status: 'ready', epoch: snapshot.reset_epoch })
    case '/test/stable-release':
      release = { ...release, current: 'v2.0.0', versions: [], status: 'ready' }
      return res.writeHead(204).end()
    case releasePath:
      if (req.method === 'POST') {
        const chunks = []
        for await (const chunk of req) chunks.push(chunk)
        assert.equal(req.headers['content-type'], 'text/plain')
        const version = Buffer.concat(chunks).toString()
        releaseRequests.push(version)
        if (version) release = { ...release, current: version, status: 'idle' }
        else if (release.current === 'v2.0.0')
          release = { ...release, status: 'ready', versions: ['v2.0.0', 'v1.18.0', 'v9.9.9-preview.1'] }
        else release = { ...release, status: 'ready', versions: releaseRequests.length > 1
          ? ['v0.1.0-preview.10', 'v0.1.0-preview.9', 'v0.1.0-preview.8', 'v9.9.9'] : [] }
        return res.writeHead(202).end()
      }
      return json(release)
    case wifiPath:
      if (req.method === 'POST') {
        const chunks = []
        for await (const chunk of req) chunks.push(chunk)
        const action = Buffer.concat(chunks).toString()
        wifiRequests.push(action)
        if (action === 'check') wifi = { ...wifi, latest: '3.1.0', status: 'ready' }
        if (action === 'install') wifi = { ...wifi, current: '3.1.0', status: 'idle' }
        return res.writeHead(202).end()
      }
      return json(wifi)
    case '/api/firmware':
      assert.equal(req.method, 'GET')
      ++bootChecks
      if (bootChecks > 1) release.status = 'ready'
      return json({ boot_verified: bootChecks > 1 })
    case '/espframe/api/v1/wifi/networks':
      assert.equal(req.method, 'POST')
      return json({ networks: ['Home', 'Family & friends'] })
    case '/espframe/api/v1/wifi':
      if (req.method === 'POST') {
        assert.equal(req.headers['content-type'], 'application/x-www-form-urlencoded')
        const chunks = []
        for await (const chunk of req) chunks.push(chunk)
        const fields = Object.fromEntries(new URLSearchParams(Buffer.concat(chunks).toString()))
        wifiNetworkWrites.push(fields)
        wifiNetworks.primary_ssid = fields.ssid
        wifiNetworks.primary_password_saved = !!fields.password
      } else {
        assert.equal(req.method, 'GET')
      }
      return json(wifiNetworks)
    case '/espframe/api/v1/identity':
      return json({ name: snapshot.values.frame_name, friendly_name: snapshot.values.frame_name,
        hostname: snapshot.values.frame_name.toLowerCase().replaceAll(' ', '-'), ip_address: '192.168.0.12', restart_required: false })
    case '/favicon.ico':
      return res.writeHead(404).end()
    default:
      unexpected.push(req.url)
      return res.writeHead(404).end()
  }
})

await new Promise(resolve => server.listen(0, '127.0.0.1', resolve))
try {
  // Card management polls, then the reset reloads the page within the same budget.
  const chrome = spawn(process.env.CHROME_BIN || 'google-chrome', [
    '--headless', '--no-sandbox', '--disable-background-networking', '--dump-dom', '--virtual-time-budget=120000',
    'http://127.0.0.1:' + server.address().port + '/?developer=experimental',
  ], { signal: AbortSignal.timeout(18000) })
  let page = ''
  chrome.stdout.on('data', chunk => { page += chunk })
  await new Promise((resolve, reject) => {
    chrome.on('error', reject)
    chrome.on('close', code => code === 0 ? resolve() : reject(new Error('Chrome exited with ' + code)))
  })
  assert.equal(page.match(/data-result="([^"]*)"/)?.[1], 'passed')
  assert.deepEqual(writes.slice(0, -3), [
    { wireguard_enabled: true },
    { wireguard_endpoint: 'vpn.example.test' },
    { wireguard_dns_servers: '10.0.0.1, 10.0.0.2' },
    { wireguard_private_key: 'A'.repeat(43) + '=' },
    { interval: '30 seconds' },
    { interval: '43 seconds' },
    { single_portrait_framing: 'Fit' },
    { portrait_pair_framing: 'Fill' },
    { portrait_pair_divider: 'White' },
    { photo_metadata_location_format: 'City' },
    { text_shadow_level: 0 },
    { photo_order: 'Cycle through all photos' },
    { photo_source: 'Memories' },
    { photo_source: 'Custom' },
    { album_ids: '22222222-2222-4222-8222-222222222222', album_labels: '["Family trip"]' },
    { album_matching: 'All selected albums' },
    { inclusion_matching: 'Match any enabled group' },
    { date_filter_enabled: true, date_filter_mode: 'Fixed Range', date_from: '0096-02-29', date_to: '', relative_amount: 1, relative_unit: 'Years' },
    { photo_source_mode: 'album', album_id: 'aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa' },
    { photo_source_mode: 'custom' },
    { immich_url: 'https://new-photos.test/api' },
    { api_key: 'replacement-test-key' },
    { brightness_day: 87 },
    { schedule_wake_timeout: 73 },
    { c6_auto_update: false },
    { update_frequency: 'Weekly' },
    { auto_update: false },
    { diagnostics_enabled: true },
    { diagnostics_enabled: false },
    { wireguard_enabled: false },
    { wireguard_enabled: true },
    { wireguard_enabled: false },
    { developer_features_enabled: true },
    { screen_rotation: '90', portrait_pairing: false },
    { developer_features_enabled: false, screen_rotation: '0' },
    { show_clock: false },
    { photo_metadata_album_enabled: true },
    { timezone: 'Asia/Tokyo (GMT+9)' },
    { ntp_server_2: 'time.example.test' },
  ].map(values => ({ api_version: 1, reset_epoch: 2, values })))
  const restored = { immich_url: 'https://backup-photos.test/api', brightness_day: 77, photo_metadata_album_enabled: true,
    interval: '47 seconds', schedule_wake_timeout: 83, single_portrait_framing: 'Follow photo framing',
    portrait_pair_framing: 'Fit', photo_order: 'Random', c6_auto_update: true, text_shadow_level: 35 }
  assert.deepEqual(writes.slice(-3), [
    { api_version: 1, reset_epoch: 3, values: { immich_url: 'https://setup-photos.test/api', api_key: 'setup-key' } },
    { api_version: 1, reset_epoch: 3, values: { ...restored, photo_metadata_location_format: 'Country' } },
    { api_version: 1, reset_epoch: 3, values: { ...restored, photo_metadata_location_enabled: false } },
  ])
  assert.deepEqual(deviceActions, ['reboot', 'reboot', 'customization'])
  assert.equal(captureRequests, 3)
  assert.equal(logExports, 2)
  assert.deepEqual(logPositions, [0, 1, 1, 2, 3, 0])
  assert.deepEqual(releaseRequests, ['', '', 'v0.1.0-preview.10', 'v0.1.0-preview.8', ''])
  assert.deepEqual(wifiRequests, ['check', 'install'])
  assert.deepEqual(wifiNetworkWrites, [{ ssid: 'Family & friends', password: 'fixture password+' }])
  assert.equal(restartsObserved, 1)
  assert.ok(unchangedReads > 0, 'idle polling should receive empty 304 replies')
  assert.ok(bootChecks > 2)
  assert.deepEqual(unexpected, [])
  assert.deepEqual(tailscaleActions, ['connect', 'disconnect', 'connect', 'disconnect'])
  console.log('Shared admin verified VPN switching, photo sources, display settings, firmware updates, backups, diagnostics, logs and resets')
} finally {
  server.close()
}
