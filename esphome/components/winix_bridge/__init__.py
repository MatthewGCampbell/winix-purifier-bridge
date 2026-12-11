"""winix_bridge - ESPHome port of the WinixMqtt UNO R4 WiFi sketch."""

from esphome import pins
import esphome.codegen as cg
from esphome.components import uart
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_NUMBER, CONF_TX_PIN
from esphome.core import CORE

DEPENDENCIES = ["uart"]

CONF_WINIX_BRIDGE_ID = "winix_bridge_id"
CONF_OEM_RESET_PIN = "oem_reset_pin"
CONF_DEFAULT_FILTER_LIFETIME = "default_filter_lifetime"
CONF_MODULE_VERSION = "module_version"

winix_bridge_ns = cg.esphome_ns.namespace("winix_bridge")
WinixBridge = winix_bridge_ns.class_("WinixBridge", cg.Component, uart.UARTDevice)

CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(WinixBridge),
            # Q16 single leg (OEM WiFi module RESETn). Pin LOW = module held in reset.
            # Leave out if Q16 is tied to GND permanently.
            cv.Optional(CONF_OEM_RESET_PIN): pins.gpio_output_pin_schema,
            # Used until the purifier sends a real A240 (it only does that when it boots).
            cv.Optional(CONF_DEFAULT_FILTER_LIFETIME, default=6480): cv.int_range(
                min=1, max=65535
            ),
            # The number the OEM module answers AT*ICT*MIB=32 with.
            cv.Optional(CONF_MODULE_VERSION, default=7596): cv.int_range(
                min=0, max=65535
            ),
        }
    )
    .extend(uart.UART_DEVICE_SCHEMA)
    .extend(cv.COMPONENT_SCHEMA)
)

FINAL_VALIDATE_SCHEMA = uart.final_validate_device_schema(
    "winix_bridge", baud_rate=115200, require_tx=True, require_rx=True
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await uart.register_uart_device(var, config)

    cg.add(var.set_default_filter_lifetime(config[CONF_DEFAULT_FILTER_LIFETIME]))
    cg.add(var.set_module_version(config[CONF_MODULE_VERSION]))

    if CONF_OEM_RESET_PIN in config:
        pin = await cg.gpio_pin_expression(config[CONF_OEM_RESET_PIN])
        cg.add(var.set_oem_reset_pin(pin))

    # The TX pin has to be let go while the OEM module is enabled, so the
    # component needs to know which GPIO the UART transmits on.
    for uart_conf in CORE.config.get("uart", []):
        if uart_conf[CONF_ID] == config[uart.CONF_UART_ID]:
            tx_pin = uart_conf.get(CONF_TX_PIN)
            if isinstance(tx_pin, dict) and CONF_NUMBER in tx_pin:
                cg.add(var.set_tx_gpio(tx_pin[CONF_NUMBER]))
