import esphome.codegen as cg
from esphome.components import fan
import esphome.config_validation as cv
from esphome.const import CONF_ID

from . import CONF_WINIX_BRIDGE_ID, WinixBridge, winix_bridge_ns

DEPENDENCIES = ["winix_bridge"]

WinixFan = winix_bridge_ns.class_("WinixFan", fan.Fan)

CONFIG_SCHEMA = fan.fan_schema(WinixFan).extend(
    {cv.GenerateID(CONF_WINIX_BRIDGE_ID): cv.use_id(WinixBridge)}
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await fan.register_fan(var, config)
    await cg.register_parented(var, config[CONF_WINIX_BRIDGE_ID])
    parent = await cg.get_variable(config[CONF_WINIX_BRIDGE_ID])
    cg.add(parent.set_fan(var))
