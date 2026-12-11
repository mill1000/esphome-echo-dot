import esphome.codegen as cg
from esphome.components import media_source
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_NUM_CHANNELS, CONF_SAMPLE_RATE
from esphome.types import ConfigType

CODEOWNERS = []
AUTO_LOAD = ["media_source"]

audio_ffmpeg_ns = cg.esphome_ns.namespace("audio_ffmpeg")
AudioFFmpegMediaSource = audio_ffmpeg_ns.class_(
    "AudioFFmpegMediaSource", cg.Component, media_source.MediaSource
)

CONF_FFMPEG_PATH = "ffmpeg_path"

CONFIG_SCHEMA = (
    media_source.media_source_schema(AudioFFmpegMediaSource)
    .extend(
        {
            # Device path to the pinned static ffmpeg binary.
            cv.Optional(CONF_FFMPEG_PATH, default="/data/local/dot/ffmpeg"): cv.string,
            # Output format handed to the pipeline: the Music stream's native
            # 48 kHz stereo. ffmpeg resamples/downmixes any source format to it.
            cv.Optional(CONF_SAMPLE_RATE, default=48000): cv.int_range(
                min=8000, max=48000
            ),
            cv.Optional(CONF_NUM_CHANNELS, default=2): cv.int_range(min=1, max=2),
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
)


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await media_source.register_media_source(var, config)

    cg.add(var.set_ffmpeg_path(config[CONF_FFMPEG_PATH]))
    cg.add(var.set_sample_rate(config[CONF_SAMPLE_RATE]))
    cg.add(var.set_num_channels(config[CONF_NUM_CHANNELS]))
