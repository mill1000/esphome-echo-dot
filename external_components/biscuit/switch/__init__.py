"""Biscuit switch platform.

- ``mute`` — two-way drive of the hardware privacy latch: a physical
  press toggles it (KEY_MUTE event); an HA write engages/releases the
  latch itself (software cut/release) so the latch LED and the device's
  own state machine agree; audiod ``AllowMic`` follows both ways.
- ``led_brightness`` — privacy latch LED intensity while engaged
  (ON = full, OFF = dim); re-synced from the driver file every 2 s.

docs/M2.md §3.3, §3.4.
"""

import esphome.codegen as cg
from esphome.components import switch
import esphome.config_validation as cv

from .. import CONF_BISCUIT_ID, BiscuitComponent, biscuit_ns

DEPENDENCIES = ["biscuit"]

BiscuitMuteSwitch = biscuit_ns.class_("BiscuitMuteSwitch", switch.Switch, cg.Component)
BiscuitLedBrightness = biscuit_ns.class_(
    "BiscuitLedBrightness", switch.Switch, cg.Component
)

CONF_MUTE = "mute"
CONF_LED_BRIGHTNESS = "led_brightness"

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_BISCUIT_ID): cv.use_id(BiscuitComponent),
        cv.Required(CONF_MUTE): switch.switch_schema(
            BiscuitMuteSwitch, icon="mdi:microphone-off"
        ),
        cv.Required(CONF_LED_BRIGHTNESS): switch.switch_schema(
            BiscuitLedBrightness, icon="mdi:brightness-6"
        ),
    }
)


async def to_code(config):
    parent = await cg.get_variable(config[CONF_BISCUIT_ID])
    mute = await switch.new_switch(config[CONF_MUTE])
    await cg.register_component(mute, config[CONF_MUTE])
    cg.add(mute.set_controller(parent))
    cg.add(parent.set_mute_switch(mute))

    led = await switch.new_switch(config[CONF_LED_BRIGHTNESS])
    await cg.register_component(led, config[CONF_LED_BRIGHTNESS])
    cg.add(led.set_controller(parent))
    cg.add(parent.set_led_brightness_switch(led))
