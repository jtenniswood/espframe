# Build the legacy firmware locally

Run the ESPHome build for your display revision from the repository root.

```bash
docker run --rm -v "${PWD}:/config" ghcr.io/esphome/esphome:2026.11.1 compile /config/builds/guition-esp32-p4-jc8012p4a1.factory.yaml
docker run --rm -v "${PWD}:/config" ghcr.io/esphome/esphome:2026.11.1 compile /config/builds/guition-esp32-p4-jc8012p4a1-v2.factory.yaml
docker run --rm -v "${PWD}:/config" ghcr.io/esphome/esphome:2026.11.1 compile /config/builds/guition-esp32-p4-jc8012p4a1-v3.factory.yaml
docker run --rm -v "${PWD}:/config" ghcr.io/esphome/esphome:2026.11.1 compile /config/builds/seeed-ee03.factory.yaml
```

For ESPHome 2026.11.1, you can pass `-s esp32_hosted_legacy_reset false` before
`compile` to omit the deprecated Wi-Fi coprocessor reset setting. ESPHome
2026.10 requires that setting.

ESPHome 2026.11.1 builds the P4 host with ESP-Hosted 3.1.0 by default. If you're
building with ESPHome 2026.10 for a frame that already reports `3.1.0` under
**ESP32-C6: Current Firmware**, add `-s esp32_hosted_use_v3 true` before `compile`
to match the P4 host driver to the installed coprocessor firmware.

For a custom package configuration saved as `espframe.yaml`, install from the
Device Builder dashboard or run `esphome run espframe.yaml`.
