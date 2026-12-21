"""Biscuit (Echo Dot Gen 2) device layer."""

import esphome.codegen as cg
from esphome.components.dot import (
    AUDIO_OPTIONS,
    CONF_AUDIO,
    CONF_CAPTURE_STREAM,
    CONF_PLAYBACK_STREAM,
    DotComponent,
    dot_ns,
)
import esphome.config_validation as cv
from esphome.const import CONF_BUFFER_DURATION, CONF_ID
from esphome.core import CoroPriority, coroutine_with_priority

# Auto-load base "dot" component
AUTO_LOAD = ["dot"]

biscuit_ns = cg.esphome_ns.namespace("biscuit")
BiscuitComponent = biscuit_ns.class_("BiscuitComponent", DotComponent)

CONF_FRAME_PATH = "frame_path"

AUDIO_SCHEMA = AUDIO_OPTIONS

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(DotComponent),
        cv.Required(CONF_FRAME_PATH): cv.string,
        cv.Optional(CONF_AUDIO, default={}): AUDIO_SCHEMA,
    }
)


@coroutine_with_priority(CoroPriority.CORE)
async def to_code(config):
    cg.add_global(dot_ns.using)
    cg.add_global(biscuit_ns.using)

    # Construct the biscuit subclass but type the pointer as the base
    # type so entity platforms polymorphically reach it.
    var = cg.Pvariable(config[CONF_ID], BiscuitComponent.new())
    await cg.register_component(var, config)
    cg.add(var.set_ring_frame_path(config[CONF_FRAME_PATH]))

    audio_config = config[CONF_AUDIO]
    cg.add(var.set_capture_stream(audio_config[CONF_CAPTURE_STREAM]))
    cg.add(var.set_playback_stream(audio_config[CONF_PLAYBACK_STREAM]))
    cg.add(var.set_buffer_duration(audio_config[CONF_BUFFER_DURATION]))
