"""ESPHome-Komponente: SystaComfort II ueber die lokale Service-Schnittstelle (UDP 7260)
auslesen - Nachbau der systa-bridge (Python/MQTT) direkt auf dem ESP32.

NUR LESEND: Es werden ausschliesslich die Monitoring- und Speicher-Lesebefehle
gesendet, die auch die Wartungssoftware SystaService benutzt
(16, 17, 1c 0c 18, 14, 1c 0c 03 <adr> <n>, 1c 24 02).
"""
import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import binary_sensor, sensor, text_sensor, time
from esphome.const import (
    CONF_ID,
    CONF_PASSWORD,
    CONF_PORT,
    DEVICE_CLASS_CONNECTIVITY,
    DEVICE_CLASS_DURATION,
    DEVICE_CLASS_ENERGY,
    DEVICE_CLASS_POWER,
    DEVICE_CLASS_TEMPERATURE,
    DEVICE_CLASS_VOLUME_FLOW_RATE,
    ENTITY_CATEGORY_DIAGNOSTIC,
    STATE_CLASS_MEASUREMENT,
    STATE_CLASS_TOTAL_INCREASING,
    UNIT_CELSIUS,
    UNIT_HOUR,
    UNIT_KILOWATT,
    UNIT_KILOWATT_HOURS,
    UNIT_PERCENT,
)

AUTO_LOAD = ["sensor", "text_sensor", "binary_sensor"]
CODEOWNERS = []

ns = cg.esphome_ns.namespace("systa_client")
SystaClient = ns.class_("SystaClient", cg.Component)

CONF_HOST = "host"
CONF_TIME_ID = "time_id"
CONF_KEEPALIVE = "keepalive"
CONF_PARAM_INTERVAL = "param_interval"
CONF_SOLAR_PARAM_INTERVAL = "solar_param_interval"

M = STATE_CLASS_MEASUREMENT
TI = STATE_CLASS_TOTAL_INCREASING


def _temp(cat=None):
    kw = dict(unit_of_measurement=UNIT_CELSIUS, accuracy_decimals=1,
              device_class=DEVICE_CLASS_TEMPERATURE, state_class=M)
    if cat:
        kw["entity_category"] = cat
    return sensor.sensor_schema(**kw)


def _pct():
    return sensor.sensor_schema(unit_of_measurement=UNIT_PERCENT, accuracy_decimals=0, state_class=M)


# Schluessel = Bezeichner in der Bridge (systa_bridge.py)
TEMP_KEYS = [
    # fc 29 0c 01
    "aussentemperatur", "warmwasser", "kessel_vorlauf", "kessel_ruecklauf",
    "hk1_raum", "hk2_raum", "hk1_vorlauf", "hk2_vorlauf", "hk1_ruecklauf", "hk2_ruecklauf",
    "puffer_oben", "puffer_unten", "zirkulation",
    # fc 29 0c 02
    "hk1_raum_soll", "hk2_raum_soll", "hk1_vorlauf_soll", "hk2_vorlauf_soll",
    "warmwasser_soll", "puffer_soll",
    # fc 3e 24 01
    "solar_kollektor", "solar_speicher_oben", "solar_vorlauf", "solar_aussen", "solar_ruecklauf",
    "solar_kollektor_max_heute",
]
CONFIG_TEMP_KEYS = [
    "einst_hk1_raum_normal", "einst_hk1_raum_komfort", "einst_hk1_raum_absenken",
    "einst_hk1_fusspunkt", "einst_hk1_max_vorlauf",
    "einst_hk2_raum_normal", "einst_hk2_raum_komfort", "einst_hk2_raum_absenken",
    "einst_hk2_fusspunkt", "einst_hk2_max_vorlauf",
    "einst_ww_soll", "einst_ww_komfort", "einst_puffer_max",
    "einst_solar_ww_soll", "einst_solar_speicher_max",
]
SENSORS = {k: _temp() for k in TEMP_KEYS}
SENSORS.update({k: _temp() for k in CONFIG_TEMP_KEYS})
SENSORS.update({
    "einst_hk1_steilheit": sensor.sensor_schema(accuracy_decimals=1),
    "einst_hk2_steilheit": sensor.sensor_schema(accuracy_decimals=1),
    "kesselpumpe": _pct(), "hk1_pumpe": _pct(), "hk2_pumpe": _pct(), "solarpumpe_drehzahl": _pct(),
    "kessel_betriebsstunden": sensor.sensor_schema(unit_of_measurement=UNIT_HOUR, accuracy_decimals=0,
                                                   device_class=DEVICE_CLASS_DURATION, state_class=TI),
    "kessel_starts": sensor.sensor_schema(accuracy_decimals=0, icon="mdi:counter", state_class=TI),
    "solar_volumenstrom": sensor.sensor_schema(unit_of_measurement="L/min", accuracy_decimals=1,
                                               device_class=DEVICE_CLASS_VOLUME_FLOW_RATE, state_class=M),
    "solar_leistung": sensor.sensor_schema(unit_of_measurement=UNIT_KILOWATT, accuracy_decimals=1,
                                           device_class=DEVICE_CLASS_POWER, state_class=M),
    "solar_tagesgewinn": sensor.sensor_schema(unit_of_measurement=UNIT_KILOWATT_HOURS, accuracy_decimals=1,
                                              device_class=DEVICE_CLASS_ENERGY, state_class=TI),
    "solar_gesamtgewinn": sensor.sensor_schema(unit_of_measurement=UNIT_KILOWATT_HOURS, accuracy_decimals=1,
                                               device_class=DEVICE_CLASS_ENERGY, state_class=TI),
    "solar_pumpe_laufzeit": sensor.sensor_schema(unit_of_measurement=UNIT_HOUR, accuracy_decimals=1,
                                                 device_class=DEVICE_CLASS_DURATION, state_class=TI),
    "solar_stagnation": sensor.sensor_schema(unit_of_measurement=UNIT_HOUR, accuracy_decimals=1,
                                             device_class=DEVICE_CLASS_DURATION, state_class=TI),
    "pakete_pro_minute": sensor.sensor_schema(accuracy_decimals=0, icon="mdi:lan-connect", state_class=M,
                                              entity_category=ENTITY_CATEGORY_DIAGNOSTIC),
})
TEXTS = {
    "status_hk1": text_sensor.text_sensor_schema(icon="mdi:radiator"),
    "status_solar": text_sensor.text_sensor_schema(icon="mdi:solar-power"),
    "kessel_stoerung": text_sensor.text_sensor_schema(icon="mdi:alert-circle-outline"),
}
BINARIES = {
    "kessel_anforderung": binary_sensor.binary_sensor_schema(icon="mdi:fire"),
    "kesselpumpe_aktiv": binary_sensor.binary_sensor_schema(icon="mdi:pump"),
    "verbunden": binary_sensor.binary_sensor_schema(device_class=DEVICE_CLASS_CONNECTIVITY,
                                                    entity_category=ENTITY_CATEGORY_DIAGNOSTIC),
}

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(SystaClient),
        cv.Required(CONF_HOST): cv.ipv4address,
        cv.Optional(CONF_PORT, default=7260): cv.port,
        cv.Optional(CONF_PASSWORD, default="1234"): cv.string_strict,
        cv.Optional(CONF_TIME_ID): cv.use_id(time.RealTimeClock),
        cv.Optional(CONF_KEEPALIVE, default="30s"): cv.positive_time_period_milliseconds,
        cv.Optional(CONF_PARAM_INTERVAL, default="1h"): cv.positive_time_period_milliseconds,
        cv.Optional(CONF_SOLAR_PARAM_INTERVAL, default="5min"): cv.positive_time_period_milliseconds,
        **{cv.Optional(k): s for k, s in SENSORS.items()},
        **{cv.Optional(k): s for k, s in TEXTS.items()},
        **{cv.Optional(k): s for k, s in BINARIES.items()},
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(var.set_host(str(config[CONF_HOST])))
    cg.add(var.set_port(config[CONF_PORT]))
    cg.add(var.set_password(config[CONF_PASSWORD]))
    cg.add(var.set_intervals(config[CONF_KEEPALIVE], config[CONF_PARAM_INTERVAL],
                             config[CONF_SOLAR_PARAM_INTERVAL]))
    if CONF_TIME_ID in config:
        t = await cg.get_variable(config[CONF_TIME_ID])
        cg.add(var.set_time(t))
    for key in SENSORS:
        if key in config:
            s = await sensor.new_sensor(config[key])
            cg.add(var.add_sensor(key, s))
    for key in TEXTS:
        if key in config:
            s = await text_sensor.new_text_sensor(config[key])
            cg.add(var.add_text(key, s))
    for key in BINARIES:
        if key in config:
            s = await binary_sensor.new_binary_sensor(config[key])
            cg.add(var.add_binary(key, s))
