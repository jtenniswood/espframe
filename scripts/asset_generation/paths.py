from __future__ import annotations

from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]
LEGACY_PRODUCT_PATH = ROOT / "product" / "espframe.json"
TIMEZONES_PATH = ROOT / "components" / "espframe" / "timezones.py"
TZ_HEADER_PATH = ROOT / "components" / "espframe" / "tz_data_generated.h"
TIME_YAML_PATH = ROOT / "common" / "addon" / "time.yaml"
WEB_SRC_DIR = ROOT / "docs" / "webserver" / "src"
WEB_TEMPLATE_PATH = WEB_SRC_DIR / "app.template.ts"
WEB_MODULE_PATHS = {
    "__ESPFRAME_WEB_WIFI_SETTINGS__": WEB_SRC_DIR / "wifi_settings.ts",
    "__ESPFRAME_WEB_FRAME_IDENTITY__": WEB_SRC_DIR / "frame_identity.ts",
    "__ESPFRAME_WEB_CONTRACTS__": WEB_SRC_DIR / "web_contracts.ts",
    "__ESPFRAME_WEB_APP_SHELL__": WEB_SRC_DIR / "app_shell.ts",
    "__ESPFRAME_WEB_ENDPOINTS__": WEB_SRC_DIR / "endpoints.ts",
    "__ESPFRAME_WEB_RUNTIME_STATE__": WEB_SRC_DIR / "runtime_state.ts",
    "__ESPFRAME_WEB_STARTUP_WIZARD__": WEB_SRC_DIR / "startup_wizard.ts",
    "__ESPFRAME_WEB_SETTINGS_IMMICH_CARDS__": WEB_SRC_DIR / "settings_immich_cards.ts",
    "__ESPFRAME_WEB_SETTINGS_SCREEN_CARDS__": WEB_SRC_DIR / "settings_screen_cards.ts",
    "__ESPFRAME_WEB_SETTINGS_FIRMWARE_CARD__": WEB_SRC_DIR / "settings_firmware_card.ts",
    "__ESPFRAME_WEB_SETTINGS_CONTROLS__": WEB_SRC_DIR / "settings_controls.ts",
    "__ESPFRAME_WEB_LIVE_HELPERS__": WEB_SRC_DIR / "live_helpers.ts",
    "__ESPFRAME_WEB_BACKUP_IMPORT__": WEB_SRC_DIR / "backup_import.ts",
}
WEB_COMPAT_HELPERS_PATH = WEB_SRC_DIR / "compat.ts"
WEB_IMPORTED_MODULE_PATHS = [WEB_COMPAT_HELPERS_PATH, WEB_SRC_DIR / "setting_save.ts", WEB_SRC_DIR / "shared_controls.ts"]
WEB_STYLE_PATH = WEB_SRC_DIR / "style.css"
WEB_SUPPORT_BUTTON_IMAGE_PATH = WEB_SRC_DIR / "buy_me_a_coffee_button.webp.b64"
WEB_PUBLIC_STYLE_PATH = ROOT / "docs" / "public" / "webserver" / "style.css"
WEB_APP_PATH = ROOT / "docs" / "public" / "webserver" / "app.js"
NATIVE_ADMIN_APP_PATH = ROOT / "firmware" / "native" / "main" / "web" / "admin" / "app.js"
NATIVE_WEB_APP_PATH = ROOT / "firmware" / "native" / "main" / "web" / "shared_settings.js"
