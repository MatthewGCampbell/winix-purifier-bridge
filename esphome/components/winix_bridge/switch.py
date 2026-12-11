import esphome.codegen as cg
from esphome.components import switch
import esphome.config_validation as cv
from esphome.const import ENTITY_CATEGORY_CONFIG

from . import CONF_WINIX_BRIDGE_ID, WinixBridge, winix_bridge_ns

DEPENDENCIES = ["winix_bridge"]

CONF_PLASMAWAVE = "plasmawave"
CONF_OEM_WIFI = "oem_wifi"

WinixPlasmawaveSwitch = winix_bridge_ns.class_("WinixPlasmawaveSwitch", switch.Switch)
WinixOemWifiSwitch = winix_bridge_ns.class_("WinixOemWifiSwitch", switch.Switch)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_WINIX_BRIDGE_ID): cv.use_id(WinixBridge),
        cv.Optional(CONF_PLASMAWAVE): switch.switch_schema(
            WinixPlasmawaveSwitch, icon="mdi:creation"
        ),
        # Hands the UART back to the original Winix module / app. Needs oem_reset_pin.
        cv.Optional(CONF_OEM_WIFI): switch.switch_schema(
            WinixOemWifiSwitch,
            icon="mdi:wifi-cog",
            entity_category=ENTITY_CATEGORY_CONFIG,
        ),
    }
)


async def to_code(config):
    parent = await cg.get_variable(config[CONF_WINIX_BRIDGE_ID])
    for key in (CONF_PLASMAWAVE, CONF_OEM_WIFI):
        if conf := config.get(key):
            var = await switch.new_switch(conf)
            await cg.register_parented(var, config[CONF_WINIX_BRIDGE_ID])
            cg.add(getattr(parent, f"set_{key}_switch")(var))
