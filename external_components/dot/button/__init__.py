"""Echo Dot button platform."""

import esphome.codegen as cg
from esphome.components import button
import esphome.config_validation as cv

from .. import DotComponent, dot_ns

DotMuteButton = dot_ns.class_("DotMuteButton", button.Button)

CONF_MUTE = "mute"
CONF_DEVICE_ID = "device_id"

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(CONF_DEVICE_ID): cv.use_id(DotComponent),
            cv.Optional(CONF_MUTE): button.button_schema(
                DotMuteButton, icon="mdi:microphone-off"
            ),
        }
    ),
    cv.has_at_least_one_key(CONF_MUTE),
)


async def to_code(config):
    parent = await cg.get_variable(config[CONF_DEVICE_ID])

    if mute := config.get(CONF_MUTE):
        mute_var = await button.new_button(mute)
        cg.add(mute_var.set_parent(parent))
