"""EE03 photo writer using the ESPHome IT8951 driver and board presets."""

import esphome.codegen as cg
from esphome.components.it8951 import display as it8951
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_INVERT_COLORS, CONF_MIRROR_X, CONF_MODEL, CONF_ROTATION, CONF_TRANSFORM

from . import espframe_ns

AUTO_LOAD = ["it8951", *it8951.AUTO_LOAD]
DEPENDENCIES = it8951.DEPENDENCIES
FINAL_VALIDATE_SCHEMA = it8951.FINAL_VALIDATE_SCHEMA

EE03Display = espframe_ns.class_("EE03Display", it8951.IT8951Display)


def CONFIG_SCHEMA(config):
    config = it8951.CONFIG_SCHEMA(config)
    model = it8951.IT8951Model.models[config[CONF_MODEL]]
    if model.name != "SEEED-EE03" or model.get_dimensions(config) != (1872, 1404):
        raise cv.Invalid("The Espframe photo writer requires the 1872 × 1404 Seeed EE03")
    transform = config.get(CONF_TRANSFORM, {})
    if (not config[it8951.CONF_GRAYSCALE] or config[CONF_INVERT_COLORS]
            or config[CONF_ROTATION] or any(value for key, value in transform.items() if key != CONF_MIRROR_X)):
        raise cv.Invalid("The EE03 photo writer requires landscape grayscale and supports only mirror_x")
    # The upstream generator constructs the declared type and owns all SPI,
    # power, waveform, and panel configuration.
    config[CONF_ID].type = EE03Display
    return config


async def to_code(config):
    cg.add_define("ESPFRAME_EE03_DISPLAY")
    await it8951.to_code(config)
