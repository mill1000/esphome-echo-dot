"""Echo Dot button platform.

Gen 3 (donut)'s privacy latch is *engage-only* in software — the kernel driver
rejects writing 0 — so mute is modelled as a one-shot **button** that engages
the latch, not a two-state switch. Unmute is hardware-only (the physical
privacy button). Biscuit keeps the two-state ``DotMuteSwitch``; only the donut
device fragment instantiates this.
"""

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
        # new_button() creates the entity and wires it up end to end
        # (queue_entity_register + platform-component registration + the
        # on_press automations). A button has no Component lifecycle (no
        # setup/loop), so — unlike the switch/binary_sensor platforms — there
        # is no cg.register_component() call here.
        mute_var = await button.new_button(mute)
        cg.add(mute_var.set_controller(parent))
