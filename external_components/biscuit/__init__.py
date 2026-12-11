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
- ``microphone/``    — AFE-processed capture (micAsr, 16 kHz mono s16)
- ``speaker/``       — Music-stream playback (TTS / media)

The OEM master volume (LIPC ``com.doppler.audiod MainVolume``) is driven by
the media player's volume, not a standalone entity: the music input's
``set_volume`` routes it through the audio component to the device layer.

A *pure device layer*: exposes the hardware to ESPHome and glues nothing
together. The assistant (VPE-style) layer is built on top of these
entities.
"""

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.const import CONF_BUFFER_DURATION, CONF_ID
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
    CONF_BUFFER_DURATION: 200,
}


# OEM audio pipeline options — all default to the device's AFE/mixer values.
# Capture (micAsr) is fixed at 16 kHz mono s16 by the AFE and is not
# configurable; the playback (Music) stream runs at the speaker output bus's
# native 48 kHz stereo s16 by default (the drain converts the 16 kHz mono TTS
# ring to it on the way out). buffer_duration caps how deep the OEM playback
# buffer is allowed to run — see BiscuitAudioComponent::set_buffer_duration.
AUDIO_OPTIONS = cv.Schema(
    {
        cv.Optional(
            CONF_CAPTURE_STREAM, default=_DEFAULT_AUDIO_CONFIG[CONF_CAPTURE_STREAM]
        ): cv.string,
        cv.Optional(
            CONF_PLAYBACK_STREAM, default=_DEFAULT_AUDIO_CONFIG[CONF_PLAYBACK_STREAM]
        ): cv.string,
        cv.Optional(
            CONF_BUFFER_DURATION, default="200ms"
        ): cv.positive_time_period_milliseconds,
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

    # Always create audio component; link it to the device layer (LIPC surface —
    # the media player's volume drives audiod MainVolume through it).
    audio_var = cg.new_Pvariable(config["biscuit_audio_id"])
    await cg.register_component(audio_var, config)
    cg.add(audio_var.set_biscuit(var))

    # Apply the device defaults, overridden by any optional `audio:` config.
    acfg = {**_DEFAULT_AUDIO_CONFIG, **(config.get(CONF_AUDIO) or {})}
    cg.add(audio_var.set_capture_stream(acfg[CONF_CAPTURE_STREAM]))
    cg.add(audio_var.set_playback_stream(acfg[CONF_PLAYBACK_STREAM]))
    cg.add(audio_var.set_buffer_duration(acfg[CONF_BUFFER_DURATION]))
