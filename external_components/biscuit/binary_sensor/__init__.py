"""Biscuit binary sensor platform.

- ``action`` / ``volume_up`` / ``volume_down`` — momentary keys as level
  sensors: ON while the finger is down, OFF on release, OS autorepeat
  dropped. ESPHome's on_press / on_release / on_click / on_double_click /
  on_multi_click all work on that signal unmodified.
- ``aux`` — 3.5 mm jack plug state (1 s poll of the accdet driver).
"""

import esphome.codegen as cg
from esphome.components import binary_sensor
import esphome.config_validation as cv
from esphome.const import CONF_UPDATE_INTERVAL

from .. import CONF_BISCUIT_ID, BiscuitComponent, biscuit_ns

DEPENDENCIES = ["biscuit"]

BiscuitAuxSensor = biscuit_ns.class_(
    "BiscuitAuxSensor", binary_sensor.BinarySensor, cg.Component
)
BiscuitPrivacySensor = biscuit_ns.class_(
    "BiscuitPrivacySensor", binary_sensor.BinarySensor, cg.Component
)

CONF_ACTION = "action"
CONF_VOLUME_UP = "volume_up"
CONF_VOLUME_DOWN = "volume_down"
CONF_AUX = "aux"
CONF_PRIVACY = "privacy"


def _poll_interval(default: str) -> dict:
    """Configurable poll cadence for a polled biscuit entity.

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


CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_BISCUIT_ID): cv.use_id(BiscuitComponent),
        cv.Required(CONF_ACTION): binary_sensor.binary_sensor_schema(
            binary_sensor.BinarySensor, icon="mdi:gesture-tap-button"
        ),
        cv.Required(CONF_VOLUME_UP): binary_sensor.binary_sensor_schema(
            binary_sensor.BinarySensor, icon="mdi:volume-up"
        ),
        cv.Required(CONF_VOLUME_DOWN): binary_sensor.binary_sensor_schema(
            binary_sensor.BinarySensor, icon="mdi:volume-down"
        ),
        cv.Required(CONF_AUX): binary_sensor.binary_sensor_schema(
            BiscuitAuxSensor, icon="mdi:cable"
        ).extend(_poll_interval("1s")),
        # Optional: privacy-latch state (hardware mute), polled. Kept internal;
        # the assistant layer drives the ring indication from it so the ring
        # tracks the confirmed latch (and lands with the privacy LED).
        cv.Optional(CONF_PRIVACY): binary_sensor.binary_sensor_schema(
            BiscuitPrivacySensor, icon="mdi:microphone-off"
        ).extend(_poll_interval("50ms")),
    }
)


async def to_code(config):
    parent = await cg.get_variable(config[CONF_BISCUIT_ID])
    action = await binary_sensor.new_binary_sensor(config[CONF_ACTION])
    cg.add(parent.set_action_key(action))

    vol_up = await binary_sensor.new_binary_sensor(config[CONF_VOLUME_UP])
    cg.add(parent.set_volume_up_key(vol_up))

    vol_down = await binary_sensor.new_binary_sensor(config[CONF_VOLUME_DOWN])
    cg.add(parent.set_volume_down_key(vol_down))

    aux = await binary_sensor.new_binary_sensor(config[CONF_AUX])
    await cg.register_component(aux, config[CONF_AUX])
    cg.add(aux.set_controller(parent))

    if privacy := config.get(CONF_PRIVACY):
        privacy_var = await binary_sensor.new_binary_sensor(privacy)
        await cg.register_component(privacy_var, privacy)
        cg.add(privacy_var.set_controller(parent))
