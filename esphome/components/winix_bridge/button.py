import esphome.codegen as cg
from esphome.components import button
import esphome.config_validation as cv
from esphome.const import ENTITY_CATEGORY_DIAGNOSTIC

from . import CONF_WINIX_BRIDGE_ID, WinixBridge, winix_bridge_ns

DEPENDENCIES = ["winix_bridge"]

CONF_REFRESH = "refresh"

WinixRefreshButton = winix_bridge_ns.class_("WinixRefreshButton", button.Button)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_WINIX_BRIDGE_ID): cv.use_id(WinixBridge),
        # Ask the purifier for a full state report (A212)
        cv.Optional(CONF_REFRESH): button.button_schema(
            WinixRefreshButton,
            icon="mdi:refresh",
            entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
        ),
    }
)


async def to_code(config):
    if conf := config.get(CONF_REFRESH):
        var = await button.new_button(conf)
        await cg.register_parented(var, config[CONF_WINIX_BRIDGE_ID])
