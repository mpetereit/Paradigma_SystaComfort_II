"""ESPHome-Komponente: liest den Modbus-TCP-Verkehr zwischen Heizungsregler und
Pelletkessel PASSIV ueber einen W5500 am Spiegel-Port (Port-Mirroring) mit.

- W5500 laeuft im MACRAW-Modus mit abgeschaltetem MAC-Filter (promiscuous).
- Kein Netzwerk-Interface, keine IP, es wird NIE ein Paket gesendet.
- WLAN/ESPHome-API laufen unabhaengig davon.
"""
import esphome.codegen as cg
import esphome.config_validation as cv
from esphome import pins
from esphome.components import sensor, text_sensor
from esphome.components.esp32 import add_idf_sdkconfig_option, include_builtin_idf_component
from esphome.const import (
    CONF_ID,
    DEVICE_CLASS_TEMPERATURE,
    ENTITY_CATEGORY_DIAGNOSTIC,
    STATE_CLASS_MEASUREMENT,
    UNIT_CELSIUS,
    UNIT_PERCENT,
)

AUTO_LOAD = ["sensor", "text_sensor"]
CODEOWNERS = []

ns = cg.esphome_ns.namespace("kessel_sniffer")
KesselSniffer = ns.class_("KesselSniffer", cg.Component)

CONF_CLK = "clk_pin"
CONF_MOSI = "mosi_pin"
CONF_MISO = "miso_pin"
CONF_CS = "cs_pin"
CONF_INT = "interrupt_pin"
CONF_RST = "reset_pin"
CONF_PORT = "modbus_port"

# Sensoren: Schluessel -> (Register, Divisor)
REG_SENSORS = {
    "status_code": (24, 1),
    "leistung": (23, 1),
    "temperatur": (21, 10),
    "soll": (22, 10),
    "wert_27": (27, 10),
    "wert_26": (26, 10),
    "wert_33": (33, 1),
}

_temp = dict(unit_of_measurement=UNIT_CELSIUS, accuracy_decimals=1,
             device_class=DEVICE_CLASS_TEMPERATURE, state_class=STATE_CLASS_MEASUREMENT)
SENSOR_SCHEMAS = {
    "status_code": sensor.sensor_schema(accuracy_decimals=0, icon="mdi:numeric"),
    "leistung": sensor.sensor_schema(unit_of_measurement=UNIT_PERCENT, accuracy_decimals=0,
                                     icon="mdi:fire", state_class=STATE_CLASS_MEASUREMENT),
    "temperatur": sensor.sensor_schema(**_temp),
    "soll": sensor.sensor_schema(**_temp),
    # Reg 27 = "KE Pumpenfreigabe Temp" im Kesseldisplay (vom Regler geschrieben)
    "wert_27": sensor.sensor_schema(**_temp),
    "wert_26": sensor.sensor_schema(accuracy_decimals=1, state_class=STATE_CLASS_MEASUREMENT),
    "wert_33": sensor.sensor_schema(accuracy_decimals=0, state_class=STATE_CLASS_MEASUREMENT),
    "antworten_pro_minute": sensor.sensor_schema(
        accuracy_decimals=0, icon="mdi:lan-connect", state_class=STATE_CLASS_MEASUREMENT,
        entity_category=ENTITY_CATEGORY_DIAGNOSTIC),
}

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(KesselSniffer),
        cv.Required(CONF_CLK): pins.internal_gpio_output_pin_number,
        cv.Required(CONF_MOSI): pins.internal_gpio_output_pin_number,
        cv.Required(CONF_MISO): pins.internal_gpio_input_pin_number,
        cv.Required(CONF_CS): pins.internal_gpio_output_pin_number,
        cv.Required(CONF_INT): pins.internal_gpio_input_pin_number,
        cv.Optional(CONF_RST, default=-1): cv.Any(cv.int_range(min=-1, max=-1),
                                                   pins.internal_gpio_output_pin_number),
        cv.Optional(CONF_PORT, default=502): cv.port,
        cv.Optional("status"): text_sensor.text_sensor_schema(icon="mdi:fire-circle"),
        cv.Optional("register"): text_sensor.text_sensor_schema(
            icon="mdi:table", entity_category=ENTITY_CATEGORY_DIAGNOSTIC),
        **{cv.Optional(k): s for k, s in SENSOR_SCHEMAS.items()},
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(var.set_pins(config[CONF_CLK], config[CONF_MOSI], config[CONF_MISO],
                        config[CONF_CS], config[CONF_INT], config[CONF_RST]))
    cg.add(var.set_port(config[CONF_PORT]))
    if "status" in config:
        ts = await text_sensor.new_text_sensor(config["status"])
        cg.add(var.set_status_text(ts))
    if "register" in config:
        rt = await text_sensor.new_text_sensor(config["register"])
        cg.add(var.set_dump_text(rt))
    for key in SENSOR_SCHEMAS:
        if key not in config:
            continue
        s = await sensor.new_sensor(config[key])
        if key == "antworten_pro_minute":
            cg.add(var.set_rate_sensor(s))
        else:
            reg, div = REG_SENSORS[key]
            cg.add(var.add_register_sensor(reg, div, s))
    # SPI-Ethernet (W5500) im ESP-IDF-Treiber einschalten
    include_builtin_idf_component("esp_eth")
    add_idf_sdkconfig_option("CONFIG_ETH_USE_SPI_ETHERNET", True)
    add_idf_sdkconfig_option("CONFIG_ETH_SPI_ETHERNET_W5500", True)
