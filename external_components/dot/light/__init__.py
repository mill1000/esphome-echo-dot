"""Echo Dot LED ring light platform."""

import esphome.codegen as cg
from esphome.components import light
import esphome.config_validation as cv

from .. import DotComponent, dot_ns

DotRingLight = dot_ns.class_("DotRingLight", light.AddressableLight)

CONF_RING_LIGHT = "ring_light"
CONF_DEVICE_ID = "device_id"

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_DEVICE_ID): cv.use_id(DotComponent),
        cv.Required(CONF_RING_LIGHT): light.light_schema(
            DotRingLight, light.LightType.ADDRESSABLE
        ),
    }
)


async def to_code(config):
    ring = await light.new_light(config[CONF_RING_LIGHT])
    await cg.register_component(ring, config[CONF_RING_LIGHT])
    device = await cg.get_variable(config[CONF_DEVICE_ID])
    cg.add(ring.set_controller(device))
