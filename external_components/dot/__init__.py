"""Echo Dot base component.

Device-specific components should inherit from this component.
"""

import esphome.codegen as cg

# Import the keyframe effect submodule so it registers into EFFECTS_REGISTRY.
from esphome.components.dot import keyframe_effect  # noqa: F401
import esphome.config_validation as cv
from esphome.const import CONF_BUFFER_DURATION

AUTO_LOAD = ["binary_sensor", "button", "sensor", "switch"]

dot_ns = cg.esphome_ns.namespace("dot")
DotComponent = dot_ns.class_("DotComponent", cg.Component)
DotAudioComponent = dot_ns.class_("DotAudioComponent", cg.Component)

CONF_AUDIO = "audio"
CONF_CAPTURE_STREAM = "capture_stream"
CONF_PLAYBACK_STREAM = "playback_stream"

# OEM audio pipeline defaults
# Capture (micAsr) is fixed at 16 kHz mono s16 and is not configurable
# Playback (Music) stream runs at 48 kHz stereo s16 by default
# buffer_duration caps how deep the OEM playback buffer is allow to fill
_DEFAULT_AUDIO_CONFIG = {
    CONF_CAPTURE_STREAM: "micAsr",
    CONF_PLAYBACK_STREAM: "Music",
    CONF_BUFFER_DURATION: 200,
}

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
