"""Biscuit LED ring light platform.

A plain RGB light: state change -> uniform 12-segment #RRGGBB frame on
the IS31FL3236 sysfs ``frame`` node. No state machine — what the ring
shows is decided by the assistant layer (docs/M2.md §1.4).
"""

import esphome.codegen as cg
from esphome.components import light
import esphome.config_validation as cv

from .. import CONF_BISCUIT_ID, BiscuitComponent, biscuit_ns

DEPENDENCIES = ["biscuit"]

BiscuitRingLight = biscuit_ns.class_("BiscuitRingLight", light.LightOutput)

CONF_RING_LIGHT = "ring_light"

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_BISCUIT_ID): cv.use_id(BiscuitComponent),
        cv.Required(CONF_RING_LIGHT): light.light_schema(
            BiscuitRingLight, light.LightType.RGB
        ),
    }
)


async def to_code(config):
    ring = await light.new_light(config[CONF_RING_LIGHT])
    parent = await cg.get_variable(config[CONF_BISCUIT_ID])
    cg.add(ring.set_controller(parent))
    cg.add(parent.set_ring_light(ring))
