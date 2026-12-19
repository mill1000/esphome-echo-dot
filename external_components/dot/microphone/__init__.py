"""Echo Dot OEM microphone platform."""

import esphome.codegen as cg
from esphome.components import audio, microphone
import esphome.config_validation as cv
from esphome.const import CONF_ID
from esphome.types import ConfigType

from .. import DotAudioComponent, DotComponent, dot_ns

CODEOWNERS = []
DOMAIN = "dot"
MULTI_CONF = False

DotAudioMic = dot_ns.class_("DotAudioMic", microphone.Microphone, cg.Component)


def _set_limits(config: ConfigType) -> ConfigType:
    # The stock set_stream_limits returns None; cv.All yields the last
    # validator's result, so wrap it to hand the config back through.
    audio.set_stream_limits(
        min_bits_per_sample=16,
        max_bits_per_sample=16,
        min_channels=1,
        max_channels=1,
        min_sample_rate=16000,
        max_sample_rate=16000,
    )(config)
    return config


CONFIG_SCHEMA = cv.All(
    microphone.MICROPHONE_SCHEMA.extend(
        {
            cv.GenerateID(): cv.declare_id(DotAudioMic),
            # Optional: auto-resolves the single DotAudioComponent (dot.audio).
            cv.GenerateID("dot_audio_id"): cv.use_id(DotAudioComponent),
            # Optional: auto-resolves the single device controller (biscuit /
            # donut). Lets the capture thread pause while the mic is gated so a
            # muted device's wake engine idles instead of processing silence.
            cv.GenerateID("dot_device_id"): cv.use_id(DotComponent),
        }
    ),
    _set_limits,
)


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    parent = await cg.get_variable(config["dot_audio_id"])
    cg.add(var.set_parent(parent))
    device = await cg.get_variable(config["dot_device_id"])
    cg.add(var.set_controller(device))
    await microphone.register_microphone(var, config)
