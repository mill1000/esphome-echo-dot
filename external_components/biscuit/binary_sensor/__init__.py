"""Biscuit binary sensor platform.

- ``action`` / ``volume_up`` / ``volume_down`` — momentary keys as level
  sensors: ON while the finger is down, OFF on release, OS autorepeat
  dropped. ESPHome's on_press / on_release / on_click / on_double_click /
  on_multi_click all work on that signal unmodified (docs/M2.md §2).
- ``aux`` — 3.5 mm jack plug state (1 s poll of the accdet driver).
"""

import esphome.codegen as cg
from esphome.components import binary_sensor
import esphome.config_validation as cv

from .. import CONF_BISCUIT_ID, BiscuitComponent, biscuit_ns

DEPENDENCIES = ["biscuit"]

BiscuitAuxSensor = biscuit_ns.class_(
    "BiscuitAuxSensor", binary_sensor.BinarySensor, cg.Component
)

CONF_ACTION = "action"
CONF_VOLUME_UP = "volume_up"
CONF_VOLUME_DOWN = "volume_down"
CONF_AUX = "aux"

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
        ),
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
