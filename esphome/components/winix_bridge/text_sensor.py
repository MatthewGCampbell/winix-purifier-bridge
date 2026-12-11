import esphome.codegen as cg
from esphome.components import text_sensor
import esphome.config_validation as cv
from esphome.const import ENTITY_CATEGORY_DIAGNOSTIC

from . import CONF_WINIX_BRIDGE_ID, WinixBridge

DEPENDENCIES = ["winix_bridge"]

TEXT_SENSORS = {
    # S07 front-panel indicator: Good / Fair / Poor
    "air_quality": text_sensor.text_sensor_schema(icon="mdi:air-filter"),
    # A03: Auto / Manual
    "mode": text_sensor.text_sensor_schema(icon="mdi:fan-auto"),
    # A04: the speed the fan is actually running at (also while in auto)
    "fan_speed": text_sensor.text_sensor_schema(icon="mdi:fan"),
    # E01 from A230 ("00" = none)
    "error_code": text_sensor.text_sensor_schema(
        entity_category=ENTITY_CATEGORY_DIAGNOSTIC
    ),
}

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_WINIX_BRIDGE_ID): cv.use_id(WinixBridge),
        **{cv.Optional(key): schema for key, schema in TEXT_SENSORS.items()},
    }
)


async def to_code(config):
    parent = await cg.get_variable(config[CONF_WINIX_BRIDGE_ID])
    for key in TEXT_SENSORS:
        if conf := config.get(key):
            var = await text_sensor.new_text_sensor(conf)
            cg.add(getattr(parent, f"set_{key}_text_sensor")(var))
