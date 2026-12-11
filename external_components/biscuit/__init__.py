"""Biscuit (Echo Dot Gen 2) device layer — M2.

Root component: instantiates the shared ``BiscuitComponent`` controller.
The entities live under their own domains as ``platform: biscuit``
platforms in this package's submodules:

- ``light/``         — LED ring (IS31FL3236, MTK kernel sysfs ``frame``)
- ``switch/``        — mic-mute latch (two-way software cut/release) +
                       privacy LED intensity
- ``binary_sensor/`` — action / volume up / volume down keys (level
                       sensors; OS autorepeat dropped) + 3.5 mm jack
- ``number/``        — OEM volume (LIPC ``com.doppler.audiod
                       MainVolume``, 0-100)

A *pure device layer*: exposes the hardware to ESPHome and glues nothing
together. The assistant (VPE-style) layer is built on top of these
entities. Full findings: docs/M2.md.
"""

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.const import CONF_ID
from esphome.core import CoroPriority, coroutine_with_priority

biscuit_ns = cg.esphome_ns.namespace("biscuit")
BiscuitComponent = biscuit_ns.class_("BiscuitComponent", cg.Component)

CONF_BISCUIT_ID = "biscuit_id"

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(BiscuitComponent),
    }
)


@coroutine_with_priority(CoroPriority.CORE)
async def to_code(config):
    cg.add_global(biscuit_ns.using)
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
