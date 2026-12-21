"""Biscuit (Echo Dot Gen 2) device layer."""

import esphome.codegen as cg
from esphome.components.dot import (
    AUDIO_OPTIONS,
    CONF_AUDIO,
    CONF_CAPTURE_STREAM,
    CONF_PLAYBACK_STREAM,
    DotAudioComponent,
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

AUDIO_SCHEMA = AUDIO_OPTIONS.extend({cv.GenerateID(): cv.declare_id(DotAudioComponent)})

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

    # Construct the Gen-2 subclass into storage sized for it; the declared
    # pointer stays the base type so entity platforms polymorphically reach it.
    rhs = BiscuitComponent.new()
    var = cg.Pvariable(config[CONF_ID], rhs)
    await cg.register_component(var, config)
    cg.add(var.set_ring_frame_path(config[CONF_FRAME_PATH]))

    # The OEM audio pipeline: declared in the `audio:` block, constructed here,
    # and consumed by the mic / speaker platforms (auto-resolved by type).
    # Identical wiring on every device.
    acfg = config[CONF_AUDIO]
    audio_var = cg.new_Pvariable(acfg[CONF_ID])
    await cg.register_component(audio_var, acfg)
    cg.add(audio_var.set_capture_stream(acfg[CONF_CAPTURE_STREAM]))
    cg.add(audio_var.set_playback_stream(acfg[CONF_PLAYBACK_STREAM]))
    cg.add(audio_var.set_buffer_duration(acfg[CONF_BUFFER_DURATION]))
