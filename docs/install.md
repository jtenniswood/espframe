---
title: Getting Started with EspFrame
description: Buy the supported Guition touchscreen, install EspFrame from your browser, and connect your frame to WiFi and Immich.
---

<script setup>
import { VPButton } from 'vitepress/theme'
</script>

<span id="install-espframe"></span>
<span id="install-espframe-on-a-guition-esp32-p4-display"></span>

# Getting started with EspFrame

Follow these steps to get your first Immich photo on the frame. Already have the display? [Go to the installer](#steps).

<span id="supported-display"></span>

## 1. Buy the screen {#buy-the-screen}

Order the **10.1-inch Guition ESP32-P4 JC8012P4A1** touchscreen. For a desk or shelf, you can also [print a stand](https://makerworld.com/en/models/2490049-guition-p4-10inch-screen-stand#profileId-2736046).

<VPButton class="buy-screen-button" text="Buy on AliExpress" href="https://s.click.aliexpress.com/e/_c3KMTQsB" />

<img class="setup-photo" src="/espframe.png" alt="EspFrame displaying Immich photos on a Guition ESP32-P4 touchscreen" width="1024" height="828" loading="lazy" />

## 2. Install the firmware {#steps}

<span id="what-you-ll-need"></span>

<span id="connect-the-display"></span>

Open this page in **Chrome or Edge on a desktop computer**. Use a **USB-C data cable** (not a charge-only cable) to connect your computer to the **bottom USB-C port**, next to the USB-A connector on the display.

<img src="/usb-plug.png" alt="USB-C cable plugged into the bottom USB-C flashing port on the Guition ESP32-P4 display" class="setup-photo" width="1024" height="660" loading="lazy" />

<span id="flash-the-firmware"></span>
<span id="web-installer"></span>

### Choose the correct panel firmware

Choose the option that matches your display. [Identify your hardware revision](/screens/jc8012p4a1#identify-your-revision) if you’re unsure.

<EspInstallButton />

Select **Install**, choose the display’s USB port when prompted, and leave the cable connected until the frame restarts. If you’re reinstalling EspFrame, leave **Erase device** unchecked to keep your saved settings.

::: info Browser and USB help
The installer uses Web Serial, which Safari and Firefox lack. If the port does not appear, see [USB flashing help](/usb-flashing).
:::

<span id="_2-connect-to-wifi"></span>

## 3. Connect to WiFi {#connect-to-wifi}

Keep the display connected over USB after it restarts. When the installer opens the WiFi setup form, choose your home network and enter its password.

::: details If the WiFi form doesn’t appear
Connect your phone or laptop to the hotspot shown on the display. Its name usually starts with **espframe_**. If the captive portal does not open automatically, visit `http://192.168.4.1`, select your home WiFi, and save. Reconnect your phone or laptop to your home network once the frame has joined it.

Older firmware uses **espframe** without a suffix. If you’ve configured a custom setup SSID in YAML, use the name shown on the display.

[Get help with WiFi](/troubleshooting#wifi-setup-problems)
:::

<span id="_3-connect-to-immich"></span>

## 4. Connect to Immich {#connect-to-immich}

Have your Immich server URL and a [read-only Immich API key](/api-key) ready. Use your server’s IP address (for example, `http://192.168.1.30:2283`) or domain (for example, `https://photos.example.com`).

On your home network, open the **IP address shown on the frame** in your browser. Enter the **Immich Server URL** and **API Key** in the setup wizard.

Choose your timezone and clock format to finish setup. Once photos start appearing, [choose albums, memories, or other photo sources](/photo-sources).

<span id="automatic-migration-from-esphome-to-native-firmware"></span>

::: details Updating an existing EspFrame
If you’re returning from the native prototype, choose the same hardware revision and leave **Erase device** unchecked to recover your previous settings.

A frame running legacy firmware with **Auto Update** enabled can install an intermediate update and then switch to native firmware. Open **Firmware** in the frame’s web settings to see the target version and any condition the bridge is waiting for. Keep the frame powered on and let it display an Immich photo so it can finish the update and restart.
:::

<style scoped>
.buy-screen-button {
  text-decoration: none;
}

.setup-photo {
  width: min(100%, 32rem);
  height: auto;
  margin: 1rem 0;
  border-radius: 8px;
}
</style>
