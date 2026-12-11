"""Biscuit LED ring light platform.

An *addressable* RGB light: a 12-segment per-segment color buffer
(ESPHome's ``AddressableLight``) latched to the IS31FL3236 as one whole-ring
``#RRGGBB`` frame on every show.
"""

import esphome.codegen as cg
from esphome.components import light
import esphome.config_validation as cv

from .. import CONF_BISCUIT_ID, BiscuitComponent, biscuit_ns

DEPENDENCIES = ["biscuit"]

BiscuitRingLight = biscuit_ns.class_("BiscuitRingLight", light.AddressableLight)

CONF_RING_LIGHT = "ring_light"

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_BISCUIT_ID): cv.use_id(BiscuitComponent),
        cv.Required(CONF_RING_LIGHT): light.light_schema(
            BiscuitRingLight, light.LightType.ADDRESSABLE
        ),
    }
)


async def to_code(config):
    ring = await light.new_light(config[CONF_RING_LIGHT])
    await cg.register_component(ring, config[CONF_RING_LIGHT])
    parent = await cg.get_variable(config[CONF_BISCUIT_ID])
    cg.add(ring.set_controller(parent))
    cg.add(parent.set_ring_light(ring))
