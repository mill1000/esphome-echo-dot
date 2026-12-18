"""Echo Dot sensor platform."""

import esphome.codegen as cg
from esphome.components import sensor
import esphome.config_validation as cv
from esphome.const import (
    DEVICE_CLASS_FREQUENCY,
    DEVICE_CLASS_ILLUMINANCE,
    DEVICE_CLASS_SIGNAL_STRENGTH,
    DEVICE_CLASS_TEMPERATURE,
    ENTITY_CATEGORY_DIAGNOSTIC,
    STATE_CLASS_MEASUREMENT,
    UNIT_CELSIUS,
    UNIT_DECIBEL_MILLIWATT,
    UNIT_LUX,
    UNIT_PERCENT,
)
from esphome.types import ConfigType

from .. import dot_ns

WifiRssiSensor = dot_ns.class_("WifiRssiSensor", sensor.Sensor, cg.PollingComponent)
CpuSensor = dot_ns.class_("CpuSensor", sensor.Sensor, cg.PollingComponent)
MemorySensor = dot_ns.class_("MemorySensor", sensor.Sensor, cg.PollingComponent)
TemperatureSensor = dot_ns.class_(
    "TemperatureSensor", sensor.Sensor, cg.PollingComponent
)
CpuFreqSensor = dot_ns.class_("CpuFreqSensor", sensor.Sensor, cg.PollingComponent)
WifiLinkSpeedSensor = dot_ns.class_(
    "WifiLinkSpeedSensor", sensor.Sensor, cg.PollingComponent
)
AmbientLightSensor = dot_ns.class_(
    "AmbientLightSensor", sensor.Sensor, cg.PollingComponent
)

CONF_WIFI_RSSI = "wifi_rssi"
CONF_WIFI_LINK_SPEED = "wifi_link_speed"
CONF_CPU = "cpu"
CONF_CPU_FREQ = "cpu_freq"
CONF_MEMORY = "memory"
CONF_TEMPERATURE = "temperature"
CONF_AMBIENT_LIGHT = "ambient_light"
CONF_INTERFACE = "interface"
CONF_ZONE = "zone"


_DEFAULT_INTERFACE = "wlan0"
_DEFAULT_THERMAL_ZONE = "cpu"


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.Optional(CONF_WIFI_RSSI): sensor.sensor_schema(
                WifiRssiSensor,
                accuracy_decimals=0,
                unit_of_measurement=UNIT_DECIBEL_MILLIWATT,
                device_class=DEVICE_CLASS_SIGNAL_STRENGTH,
                state_class=STATE_CLASS_MEASUREMENT,
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            )
            .extend(
                {cv.Optional(CONF_INTERFACE, default=_DEFAULT_INTERFACE): cv.string}
            )
            .extend(cv.polling_component_schema("30s")),
            cv.Optional(CONF_WIFI_LINK_SPEED): sensor.sensor_schema(
                WifiLinkSpeedSensor,
                icon="mdi:wifi-arrow-up-down",
                accuracy_decimals=0,
                # No ESPHome unit constant for data rates; HA renders it verbatim.
                unit_of_measurement="Mbps",
                state_class=STATE_CLASS_MEASUREMENT,
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            )
            .extend(
                {cv.Optional(CONF_INTERFACE, default=_DEFAULT_INTERFACE): cv.string}
            )
            .extend(cv.polling_component_schema("30s")),
            cv.Optional(CONF_CPU): sensor.sensor_schema(
                CpuSensor,
                icon="mdi:cpu-32-bit",
                accuracy_decimals=0,
                unit_of_measurement=UNIT_PERCENT,
                state_class=STATE_CLASS_MEASUREMENT,
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ).extend(cv.polling_component_schema("60s")),
            cv.Optional(CONF_CPU_FREQ): sensor.sensor_schema(
                CpuFreqSensor,
                accuracy_decimals=0,
                unit_of_measurement="MHz",
                device_class=DEVICE_CLASS_FREQUENCY,
                state_class=STATE_CLASS_MEASUREMENT,
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ).extend(cv.polling_component_schema("60s")),
            cv.Optional(CONF_MEMORY): sensor.sensor_schema(
                MemorySensor,
                icon="mdi:memory",
                accuracy_decimals=0,
                unit_of_measurement=UNIT_PERCENT,
                state_class=STATE_CLASS_MEASUREMENT,
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ).extend(cv.polling_component_schema("60s")),
            cv.Optional(CONF_TEMPERATURE): sensor.sensor_schema(
                TemperatureSensor,
                accuracy_decimals=1,
                unit_of_measurement=UNIT_CELSIUS,
                device_class=DEVICE_CLASS_TEMPERATURE,
                state_class=STATE_CLASS_MEASUREMENT,
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            )
            .extend({cv.Optional(CONF_ZONE, default=_DEFAULT_THERMAL_ZONE): cv.string})
            .extend(cv.polling_component_schema("60s")),
            cv.Optional(CONF_AMBIENT_LIGHT): sensor.sensor_schema(
                AmbientLightSensor,
                accuracy_decimals=0,
                unit_of_measurement=UNIT_LUX,
                device_class=DEVICE_CLASS_ILLUMINANCE,
                state_class=STATE_CLASS_MEASUREMENT,
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ).extend(cv.polling_component_schema("15s")),
        }
    ),
    cv.has_at_least_one_key(
        CONF_WIFI_RSSI,
        CONF_WIFI_LINK_SPEED,
        CONF_CPU,
        CONF_CPU_FREQ,
        CONF_MEMORY,
        CONF_TEMPERATURE,
        CONF_AMBIENT_LIGHT,
    ),
)


async def to_code(config: ConfigType) -> None:
    if (cfg := config.get(CONF_WIFI_RSSI)) is not None:
        var = await sensor.new_sensor(cfg)
        await cg.register_component(var, cfg)
        cg.add(var.set_interface(cfg[CONF_INTERFACE]))

    if (cfg := config.get(CONF_WIFI_LINK_SPEED)) is not None:
        var = await sensor.new_sensor(cfg)
        await cg.register_component(var, cfg)
        cg.add(var.set_interface(cfg[CONF_INTERFACE]))

    if (cfg := config.get(CONF_CPU)) is not None:
        var = await sensor.new_sensor(cfg)
        await cg.register_component(var, cfg)

    if (cfg := config.get(CONF_CPU_FREQ)) is not None:
        var = await sensor.new_sensor(cfg)
        await cg.register_component(var, cfg)

    if (cfg := config.get(CONF_MEMORY)) is not None:
        var = await sensor.new_sensor(cfg)
        await cg.register_component(var, cfg)

    if (cfg := config.get(CONF_TEMPERATURE)) is not None:
        var = await sensor.new_sensor(cfg)
        await cg.register_component(var, cfg)
        cg.add(var.set_zone(cfg[CONF_ZONE]))

    if (cfg := config.get(CONF_AMBIENT_LIGHT)) is not None:
        var = await sensor.new_sensor(cfg)
        await cg.register_component(var, cfg)
