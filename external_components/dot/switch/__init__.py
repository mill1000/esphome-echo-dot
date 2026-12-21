"""Echo Dot switch platform."""

import esphome.codegen as cg
from esphome.components import switch
import esphome.config_validation as cv
from esphome.const import CONF_UPDATE_INTERVAL

from .. import DotComponent, dot_ns

DotMuteSwitch = dot_ns.class_("DotMuteSwitch", switch.Switch, cg.Component)
DotPrivacyLedBrightnessSwitch = dot_ns.class_(
    "DotPrivacyLedBrightnessSwitch", switch.Switch, cg.Component
)

CONF_MUTE = "mute"
CONF_PRIVACY_LED_BRIGHTNESS = "privacy_led_brightness"
CONF_DEVICE_ID = "device_id"


def _poll_interval(default: str) -> dict:
    """Configurable re-sync cadence for the privacy LED brightness switch.

    ``cg.register_component`` emits ``set_update_interval()`` automatically.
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
            cv.Optional(CONF_MUTE): switch.switch_schema(
                DotMuteSwitch, icon="mdi:microphone-off"
            ),
            cv.Optional(CONF_PRIVACY_LED_BRIGHTNESS): switch.switch_schema(
                DotPrivacyLedBrightnessSwitch, icon="mdi:brightness-6"
            ).extend(_poll_interval("2s")),
        }
    ),
    cv.has_at_least_one_key(CONF_MUTE, CONF_PRIVACY_LED_BRIGHTNESS),
)


async def to_code(config):
    parent = await cg.get_variable(config[CONF_DEVICE_ID])

    if mute := config.get(CONF_MUTE):
        mute_var = await switch.new_switch(mute)
        await cg.register_component(mute_var, mute)
        cg.add(mute_var.set_controller(parent))
        cg.add(parent.set_mute_switch(mute_var))

    if led := config.get(CONF_PRIVACY_LED_BRIGHTNESS):
        led_var = await switch.new_switch(led)
        await cg.register_component(led_var, led)
        cg.add(led_var.set_controller(parent))
        cg.add(parent.set_privacy_led_brightness_switch(led_var))
