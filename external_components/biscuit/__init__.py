"""Biscuit (Echo Dot Gen 2) device layer.

Root component: instantiates the shared ``BiscuitComponent`` controller and the
OEM audio pipeline (``BiscuitAudioComponent``); both are always part of the
device. The entities live under their own domains as ``platform: biscuit``
platforms in this package's submodules:

- ``light/``         — LED ring (IS31FL3236, MTK kernel sysfs ``frame``)
- ``switch/``        — mic-mute latch (two-way software cut/release) +
                       privacy LED intensity
- ``binary_sensor/`` — action / volume up / volume down keys (level
                       sensors; OS autorepeat dropped) + 3.5 mm jack
- ``number/``        — OEM volume (LIPC ``com.doppler.audiod
                       MainVolume``, 0-100)
- ``microphone/``    — AFE-processed capture (micAsr, 16 kHz mono s16)
- ``speaker/``       — Music-stream playback (TTS / media)

A *pure device layer*: exposes the hardware to ESPHome and glues nothing
together. The assistant (VPE-style) layer is built on top of these
entities.
"""

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.const import (
    CONF_BITS_PER_SAMPLE,
    CONF_ID,
    CONF_NUM_CHANNELS,
    CONF_SAMPLE_RATE,
)
from esphome.core import CoroPriority, coroutine_with_priority

biscuit_ns = cg.esphome_ns.namespace("biscuit")
BiscuitComponent = biscuit_ns.class_("BiscuitComponent", cg.Component)
BiscuitAudioComponent = biscuit_ns.class_("BiscuitAudioComponent", cg.Component)

CONF_BISCUIT_ID = "biscuit_id"
CONF_AUDIO = "audio"
CONF_CAPTURE_STREAM = "capture_stream"
CONF_PLAYBACK_STREAM = "playback_stream"

_DEFAULT_AUDIO_CONFIG = {
    CONF_CAPTURE_STREAM: "micAsr",
    CONF_PLAYBACK_STREAM: "Music",
    CONF_SAMPLE_RATE: 16000,
    CONF_NUM_CHANNELS: 1,
    CONF_BITS_PER_SAMPLE: 16,
}


# OEM audio pipeline options — all default to the device's AFE/mixer values.
AUDIO_OPTIONS = cv.Schema(
    {
        cv.Optional(
            CONF_CAPTURE_STREAM, default=_DEFAULT_AUDIO_CONFIG[CONF_CAPTURE_STREAM]
        ): cv.string,
        cv.Optional(
            CONF_PLAYBACK_STREAM, default=_DEFAULT_AUDIO_CONFIG[CONF_PLAYBACK_STREAM]
        ): cv.string,
        cv.Optional(
            CONF_SAMPLE_RATE, default=_DEFAULT_AUDIO_CONFIG[CONF_SAMPLE_RATE]
        ): cv.positive_int,
        cv.Optional(
            CONF_NUM_CHANNELS, default=_DEFAULT_AUDIO_CONFIG[CONF_NUM_CHANNELS]
        ): cv.int_range(min=1, max=2),
        cv.Optional(
            CONF_BITS_PER_SAMPLE, default=_DEFAULT_AUDIO_CONFIG[CONF_BITS_PER_SAMPLE]
        ): cv.one_of(16),
    }
)


def _audio(value):
    return AUDIO_OPTIONS({} if value is None else value)


CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(BiscuitComponent),
        cv.GenerateID("biscuit_audio_id"): cv.declare_id(BiscuitAudioComponent),
        # Optional configuration of capture/playback streams & format.
        cv.Optional(CONF_AUDIO): _audio,
    }
)


@coroutine_with_priority(CoroPriority.CORE)
async def to_code(config):
    cg.add_global(biscuit_ns.using)
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)

    # Always create audio component
    audio_var = cg.new_Pvariable(config["biscuit_audio_id"])
    await cg.register_component(audio_var, config)

    # Apply the device defaults, overridden by any optional `audio:` config.
    acfg = {**_DEFAULT_AUDIO_CONFIG, **(config.get(CONF_AUDIO) or {})}
    cg.add(audio_var.set_capture_stream(acfg[CONF_CAPTURE_STREAM]))
    cg.add(audio_var.set_playback_stream(acfg[CONF_PLAYBACK_STREAM]))
    cg.add(audio_var.set_sample_rate(acfg[CONF_SAMPLE_RATE]))
    cg.add(audio_var.set_num_channels(acfg[CONF_NUM_CHANNELS]))
    cg.add(audio_var.set_bits_per_sample(acfg[CONF_BITS_PER_SAMPLE]))
