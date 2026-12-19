import esphome.codegen as cg
from esphome.components import media_source, number
import esphome.config_validation as cv
from esphome.const import (
    CONF_ID,
    CONF_INITIAL_VALUE,
    CONF_MAX_VALUE,
    CONF_MIN_VALUE,
    CONF_NAME,
    CONF_NUM_CHANNELS,
    CONF_RESTORE_VALUE,
    CONF_SAMPLE_RATE,
    CONF_STEP,
    UNIT_DECIBEL,
)
from esphome.types import ConfigType

CODEOWNERS = []
AUTO_LOAD = ["media_source", "number"]

audio_ffmpeg_ns = cg.esphome_ns.namespace("audio_ffmpeg")
AudioFFmpegMediaSource = audio_ffmpeg_ns.class_(
    "AudioFFmpegMediaSource", cg.Component, media_source.MediaSource
)
GainNumber = audio_ffmpeg_ns.class_("GainNumber", number.Number, cg.Component)

CONF_FFMPEG_PATH = "ffmpeg_path"
CONF_GAIN = "gain"
CONF_GAIN_NUMBER = "gain_number"


def _validate_min_max(config):
    if config[CONF_MAX_VALUE] <= config[CONF_MIN_VALUE]:
        raise cv.Invalid("max_value must be greater than min_value")
    return config


def _validate_gain(config):
    if CONF_GAIN in config and CONF_GAIN_NUMBER in config:
        raise cv.Invalid(
            f"Do not specify {CONF_GAIN} when using {CONF_GAIN_NUMBER}; "
            f"use the number's {CONF_INITIAL_VALUE} instead"
        )
    return config


CONFIG_SCHEMA = cv.All(
    media_source.media_source_schema(AudioFFmpegMediaSource)
    .extend(
        {
            # Device path to the pinned static ffmpeg binary
            cv.Optional(CONF_FFMPEG_PATH, default="/system/bin/dot/ffmpeg"): cv.string,
            # Output format handed to the pipeline: the Music stream's native
            # 48 kHz stereo. ffmpeg resamples/downmixes any source format to it.
            cv.Optional(CONF_SAMPLE_RATE, default=48000): cv.int_range(
                min=8000, max=48000
            ),
            cv.Optional(CONF_NUM_CHANNELS, default=2): cv.int_range(min=1, max=2),
            # Fixed output gain in dB applied by ffmpeg's volume filter
            cv.Optional(CONF_GAIN): cv.float_,
            # Number entity supplying the output gain in dB
            cv.Optional(CONF_GAIN_NUMBER): cv.maybe_simple_value(
                number.number_schema(
                    GainNumber,
                    icon="mdi:volume-high",
                    unit_of_measurement=UNIT_DECIBEL,
                )
                .extend(
                    {
                        cv.Optional(CONF_INITIAL_VALUE, default=0): cv.float_,
                        cv.Optional(CONF_MIN_VALUE, default=0): cv.float_,
                        cv.Optional(CONF_MAX_VALUE, default=12): cv.float_,
                        cv.Optional(CONF_STEP, default=1): cv.positive_float,
                        cv.Optional(CONF_RESTORE_VALUE, default=True): cv.boolean,
                    }
                )
                .extend(cv.COMPONENT_SCHEMA),
                _validate_min_max,
                key=CONF_NAME,
            ),
        }
    )
    .extend(cv.COMPONENT_SCHEMA),
    _validate_gain,
)


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await media_source.register_media_source(var, config)

    cg.add(var.set_ffmpeg_path(config[CONF_FFMPEG_PATH]))
    cg.add(var.set_sample_rate(config[CONF_SAMPLE_RATE]))
    cg.add(var.set_num_channels(config[CONF_NUM_CHANNELS]))

    if CONF_GAIN in config:
        cg.add(var.set_gain_db(config[CONF_GAIN]))

    if CONF_GAIN_NUMBER in config:
        gain_config = config[CONF_GAIN_NUMBER]
        gain_var = await number.new_number(
            gain_config,
            min_value=gain_config[CONF_MIN_VALUE],
            max_value=gain_config[CONF_MAX_VALUE],
            step=gain_config[CONF_STEP],
        )
        await cg.register_component(gain_var, gain_config)
        cg.add(gain_var.set_initial_value(gain_config[CONF_INITIAL_VALUE]))
        cg.add(gain_var.set_restore_value(gain_config[CONF_RESTORE_VALUE]))
        cg.add(var.set_gain_number(gain_var))
