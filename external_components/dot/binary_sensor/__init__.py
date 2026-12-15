"""Echo Dot binary sensor platform."""

import esphome.codegen as cg
from esphome.components import binary_sensor
import esphome.config_validation as cv
from esphome.const import CONF_UPDATE_INTERVAL

from .. import DotComponent, dot_ns

DotAuxSensor = dot_ns.class_("DotAuxSensor", binary_sensor.BinarySensor, cg.Component)
DotPrivacySensor = dot_ns.class_(
    "DotPrivacySensor", binary_sensor.BinarySensor, cg.Component
)

CONF_ACTION = "action"
CONF_VOLUME_UP = "volume_up"
CONF_VOLUME_DOWN = "volume_down"
CONF_AUX = "aux"
CONF_PRIVACY = "privacy"
CONF_DEVICE_ID = "device_id"


def _poll_interval(default: str) -> dict:
    """Configurable poll cadence for a polled entity.

    ``cg.register_component`` emits ``set_update_interval()`` automatically
    when this key is present, so ``to_code`` needs no explicit wiring.

    A positive period is required (no ``never``): the manual ``loop()`` poll
    cannot represent a disabled poller, and a zero/negative interval would
    busy-spin the sysfs read.
    """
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
                DotAuxSensor, icon="mdi:cable"
            ).extend(_poll_interval("1s")),
            # Optional: privacy-latch state (hardware mute), polled. The
            # assistant layer drives the ring indication from it so the ring
            # tracks the confirmed latch (and lands with the privacy LED).
            # Internal on biscuit (the Mute switch is the HA-facing control);
            # the donut fragment exposes a second copy as the HA mute state.
            cv.Optional(CONF_PRIVACY): binary_sensor.binary_sensor_schema(
                DotPrivacySensor, icon="mdi:microphone-off"
            ).extend(_poll_interval("50ms")),
        }
    ),
    cv.has_at_least_one_key(
        CONF_ACTION, CONF_VOLUME_UP, CONF_VOLUME_DOWN, CONF_AUX, CONF_PRIVACY
    ),
)


async def to_code(config):
    parent = await cg.get_variable(config[CONF_DEVICE_ID])

    if action_cfg := config.get(CONF_ACTION):
        action = await binary_sensor.new_binary_sensor(action_cfg)
        cg.add(parent.set_action_key(action))

    if vol_up_cfg := config.get(CONF_VOLUME_UP):
        vol_up = await binary_sensor.new_binary_sensor(vol_up_cfg)
        cg.add(parent.set_volume_up_key(vol_up))

    if vol_down_cfg := config.get(CONF_VOLUME_DOWN):
        vol_down = await binary_sensor.new_binary_sensor(vol_down_cfg)
        cg.add(parent.set_volume_down_key(vol_down))

    if aux_cfg := config.get(CONF_AUX):
        aux = await binary_sensor.new_binary_sensor(aux_cfg)
        await cg.register_component(aux, aux_cfg)
        cg.add(aux.set_controller(parent))

    if privacy := config.get(CONF_PRIVACY):
        privacy_var = await binary_sensor.new_binary_sensor(privacy)
        await cg.register_component(privacy_var, privacy)
        cg.add(privacy_var.set_controller(parent))
