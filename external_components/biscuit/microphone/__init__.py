import esphome.codegen as cg
from esphome.components import audio, microphone
import esphome.config_validation as cv
from esphome.const import CONF_ID
from esphome.types import ConfigType

from .. import BiscuitAudioComponent, biscuit_ns

CODEOWNERS = []
DOMAIN = "biscuit"
MULTI_CONF = False

BiscuitAudioMic = biscuit_ns.class_(
    "BiscuitAudioMic", microphone.Microphone, cg.Component
)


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
            cv.GenerateID(): cv.declare_id(BiscuitAudioMic),
            # Optional: auto-resolves the single BiscuitAudioComponent (biscuit.audio).
            cv.GenerateID("biscuit_audio_id"): cv.use_id(BiscuitAudioComponent),
        }
    ),
    _set_limits,
)


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    parent = await cg.get_variable(config["biscuit_audio_id"])
    cg.add(var.set_parent(parent))
    await microphone.register_microphone(var, config)
