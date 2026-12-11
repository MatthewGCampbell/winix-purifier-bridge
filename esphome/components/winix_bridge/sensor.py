import esphome.codegen as cg
from esphome.components import sensor
import esphome.config_validation as cv
from esphome.const import (
    DEVICE_CLASS_AQI,
    DEVICE_CLASS_DURATION,
    ENTITY_CATEGORY_DIAGNOSTIC,
    STATE_CLASS_MEASUREMENT,
    UNIT_HOUR,
    UNIT_PERCENT,
)

from . import CONF_WINIX_BRIDGE_ID, WinixBridge

DEPENDENCIES = ["winix_bridge"]

SENSORS = {
    # S08
    "aqi": sensor.sensor_schema(
        accuracy_decimals=0,
        device_class=DEVICE_CLASS_AQI,
        state_class=STATE_CLASS_MEASUREMENT,
    ),
    # S14
    "light_level": sensor.sensor_schema(
        accuracy_decimals=0,
        icon="mdi:brightness-6",
        state_class=STATE_CLASS_MEASUREMENT,
        entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
    ),
    # A21
    "filter_age": sensor.sensor_schema(
        unit_of_measurement=UNIT_HOUR,
        accuracy_decimals=0,
        device_class=DEVICE_CLASS_DURATION,
        state_class=STATE_CLASS_MEASUREMENT,
        entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
    ),
    # P01 (from A240)
    "filter_lifetime": sensor.sensor_schema(
        unit_of_measurement=UNIT_HOUR,
        accuracy_decimals=0,
        device_class=DEVICE_CLASS_DURATION,
        entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
    ),
    # 100 - 100 * A21 / P01
    "filter_remaining": sensor.sensor_schema(
        unit_of_measurement=UNIT_PERCENT,
        accuracy_decimals=0,
        icon="mdi:air-filter",
        state_class=STATE_CLASS_MEASUREMENT,
    ),
    # A05: 1 good / 2 fair / 3 poor (the Winix cloud API's "AQI" attribute)
    "air_quality_level": sensor.sensor_schema(
        accuracy_decimals=0,
        icon="mdi:air-filter",
        entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
    ),
}

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_WINIX_BRIDGE_ID): cv.use_id(WinixBridge),
        **{cv.Optional(key): schema for key, schema in SENSORS.items()},
    }
)


async def to_code(config):
    parent = await cg.get_variable(config[CONF_WINIX_BRIDGE_ID])
    for key in SENSORS:
        if conf := config.get(key):
            var = await sensor.new_sensor(conf)
            cg.add(getattr(parent, f"set_{key}_sensor")(var))
