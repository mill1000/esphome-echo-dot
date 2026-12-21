"""Echo Dot binary sensor platform."""

import esphome.codegen as cg
from esphome.components import binary_sensor
import esphome.config_validation as cv
from esphome.const import (
    CONF_UPDATE_INTERVAL,
    DEVICE_CLASS_PROBLEM,
    ENTITY_CATEGORY_DIAGNOSTIC,
)

from .. import DotComponent, dot_ns

DotAuxBinarySensor = dot_ns.class_(
    "DotAuxBinarySensor", binary_sensor.BinarySensor, cg.Component
)
DotPrivacyBinarySensor = dot_ns.class_(
    "DotPrivacyBinarySensor", binary_sensor.BinarySensor, cg.Component
)
ThermalThrottleBinarySensor = dot_ns.class_(
    "ThermalThrottleBinarySensor", binary_sensor.BinarySensor, cg.PollingComponent
)

CONF_ACTION = "action"
CONF_VOLUME_UP = "volume_up"
CONF_VOLUME_DOWN = "volume_down"
CONF_AUX = "aux"
CONF_PRIVACY = "privacy"
CONF_THERMAL_THROTTLE = "thermal_throttle"
CONF_DEVICE_ID = "device_id"


def _poll_interval(default: str) -> dict:
    """Configurable poll interval. Positive periods only (no 'never')."""
    return {
        cv.Optional(
            CONF_UPDATE_INTERVAL, default=default
        ): cv.positive_time_period_milliseconds
    }


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(CONF_DEVICE_ID): cv.use_id(DotComponent),
            cv.Optional(CONF_ACTION): binary_sensor.binary_sensor_schema(
                binary_sensor.BinarySensor, icon="mdi:gesture-tap-button"
            ),
            cv.Optional(CONF_VOLUME_UP): binary_sensor.binary_sensor_schema(
                binary_sensor.BinarySensor, icon="mdi:volume-up"
            ),
            cv.Optional(CONF_VOLUME_DOWN): binary_sensor.binary_sensor_schema(
                binary_sensor.BinarySensor, icon="mdi:volume-down"
            ),
            cv.Optional(CONF_AUX): binary_sensor.binary_sensor_schema(
                DotAuxBinarySensor, icon="mdi:audio-input-stereo-minijack"
            ).extend(_poll_interval("1s")),
            cv.Optional(CONF_PRIVACY): binary_sensor.binary_sensor_schema(
                DotPrivacyBinarySensor, icon="mdi:microphone-off"
            ).extend(_poll_interval("50ms")),
            cv.Optional(CONF_THERMAL_THROTTLE): binary_sensor.binary_sensor_schema(
                ThermalThrottleBinarySensor,
                device_class=DEVICE_CLASS_PROBLEM,
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ).extend(cv.polling_component_schema("60s")),
        }
    ),
    cv.has_at_least_one_key(
        CONF_ACTION,
        CONF_VOLUME_UP,
        CONF_VOLUME_DOWN,
        CONF_AUX,
        CONF_PRIVACY,
        CONF_THERMAL_THROTTLE,
    ),
)


async def to_code(config):
    parent = await cg.get_variable(config[CONF_DEVICE_ID])

    if action_cfg := config.get(CONF_ACTION):
        action = await binary_sensor.new_binary_sensor(action_cfg)
        cg.add(parent.set_action_key_binary_sensor(action))

    if vol_up_cfg := config.get(CONF_VOLUME_UP):
        vol_up = await binary_sensor.new_binary_sensor(vol_up_cfg)
        cg.add(parent.set_volume_up_key_binary_sensor(vol_up))

    if vol_down_cfg := config.get(CONF_VOLUME_DOWN):
        vol_down = await binary_sensor.new_binary_sensor(vol_down_cfg)
        cg.add(parent.set_volume_down_key_binary_sensor(vol_down))

    if aux_cfg := config.get(CONF_AUX):
        aux = await binary_sensor.new_binary_sensor(aux_cfg)
        await cg.register_component(aux, aux_cfg)
        cg.add(aux.set_parent(parent))

    if privacy := config.get(CONF_PRIVACY):
        privacy_var = await binary_sensor.new_binary_sensor(privacy)
        await cg.register_component(privacy_var, privacy)
        cg.add(privacy_var.set_parent(parent))
        cg.add(parent.set_privacy_binary_sensor(privacy_var))

    if thermal_cfg := config.get(CONF_THERMAL_THROTTLE):
        throttle = await binary_sensor.new_binary_sensor(thermal_cfg)
        await cg.register_component(throttle, thermal_cfg)
