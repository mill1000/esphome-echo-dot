"""Biscuit switch platform.

- ``mute`` — two-way drive of the hardware privacy latch: a physical
  press toggles it (KEY_MUTE event); an HA write engages/releases the
  latch itself (software cut/release) so the latch LED and the device's
  own state machine agree; audiod ``AllowMic`` follows both ways.
- ``privacy_led_brightness`` — privacy latch LED intensity while engaged
  (ON = full, OFF = dim); re-synced from the driver file on a configurable
  interval (default 2 s).
"""

import esphome.codegen as cg
from esphome.components import switch
import esphome.config_validation as cv
from esphome.const import CONF_UPDATE_INTERVAL

from .. import CONF_BISCUIT_ID, BiscuitComponent, biscuit_ns

DEPENDENCIES = ["biscuit"]

BiscuitMuteSwitch = biscuit_ns.class_("BiscuitMuteSwitch", switch.Switch, cg.Component)
BiscuitPrivacyLedBrightness = biscuit_ns.class_(
    "BiscuitPrivacyLedBrightness", switch.Switch, cg.Component
)

CONF_MUTE = "mute"
CONF_PRIVACY_LED_BRIGHTNESS = "privacy_led_brightness"


def _poll_interval(default: str) -> dict:
    """Configurable re-sync cadence for the privacy LED brightness switch.

    ``cg.register_component`` emits ``set_update_interval()`` automatically.
    """
    return {
        cv.Optional(
            CONF_UPDATE_INTERVAL, default=default
        ): cv.positive_time_period_milliseconds
    }


CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_BISCUIT_ID): cv.use_id(BiscuitComponent),
        cv.Required(CONF_MUTE): switch.switch_schema(
            BiscuitMuteSwitch, icon="mdi:microphone-off"
        ),
        cv.Required(CONF_PRIVACY_LED_BRIGHTNESS): switch.switch_schema(
            BiscuitPrivacyLedBrightness, icon="mdi:brightness-6"
        ).extend(_poll_interval("2s")),
    }
)


async def to_code(config):
    parent = await cg.get_variable(config[CONF_BISCUIT_ID])
    mute = await switch.new_switch(config[CONF_MUTE])
    await cg.register_component(mute, config[CONF_MUTE])
    cg.add(mute.set_controller(parent))
    cg.add(parent.set_mute_switch(mute))

    led = await switch.new_switch(config[CONF_PRIVACY_LED_BRIGHTNESS])
    await cg.register_component(led, config[CONF_PRIVACY_LED_BRIGHTNESS])
    cg.add(led.set_controller(parent))
    cg.add(parent.set_privacy_led_brightness_switch(led))
