import esphome.codegen as cg
from esphome.components import audio, speaker
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_NUM_CHANNELS, CONF_SAMPLE_RATE
from esphome.types import ConfigType

from .. import BiscuitAudioComponent, biscuit_ns

CODEOWNERS = []
DOMAIN = "biscuit"
MULTI_CONF = False

BiscuitSpeaker = biscuit_ns.class_("BiscuitSpeaker", speaker.Speaker, cg.Component)


def _set_limits(config: ConfigType) -> ConfigType:
    # The Music stream's native format: 48 kHz stereo 16-bit.
    audio.set_stream_limits(
        min_bits_per_sample=16,
        max_bits_per_sample=16,
        min_channels=2,
        max_channels=2,
        min_sample_rate=48000,
        max_sample_rate=48000,
    )(config)
    return config


CONFIG_SCHEMA = cv.All(
    speaker.SPEAKER_SCHEMA.extend(
        {
            cv.GenerateID(): cv.declare_id(BiscuitSpeaker),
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
    cg.add(parent.set_playback_sample_rate(config[CONF_SAMPLE_RATE]))
    cg.add(parent.set_playback_num_channels(config[CONF_NUM_CHANNELS]))
    await speaker.register_speaker(var, config)
