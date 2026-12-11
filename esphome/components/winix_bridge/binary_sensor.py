import esphome.codegen as cg
from esphome.components import binary_sensor
import esphome.config_validation as cv
from esphome.const import DEVICE_CLASS_CONNECTIVITY, ENTITY_CATEGORY_DIAGNOSTIC

from . import CONF_WINIX_BRIDGE_ID, WinixBridge

DEPENDENCIES = ["winix_bridge"]

CONF_LINK = "link"

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_WINIX_BRIDGE_ID): cv.use_id(WinixBridge),
        # Is the purifier's MCU answering us?
        cv.Optional(CONF_LINK): binary_sensor.binary_sensor_schema(
            device_class=DEVICE_CLASS_CONNECTIVITY,
            entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
        ),
    }
)


async def to_code(config):
    parent = await cg.get_variable(config[CONF_WINIX_BRIDGE_ID])
    if conf := config.get(CONF_LINK):
        var = await binary_sensor.new_binary_sensor(conf)
        cg.add(parent.set_link_binary_sensor(var))
