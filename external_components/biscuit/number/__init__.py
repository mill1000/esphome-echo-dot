"""Biscuit number platform.

``volume`` — OEM volume (LIPC ``com.doppler.audiod MainVolume``, 0-100).
A plain read/write: the volume keys are level sensors (binary_sensor
platform) and the assistant layer decides what a press does. Temporary
for M2 — folds into the Sendspin media player's volume at M4
(docs/M2.md §4).
"""

import esphome.codegen as cg
from esphome.components import number
import esphome.config_validation as cv

from .. import CONF_BISCUIT_ID, BiscuitComponent, biscuit_ns

DEPENDENCIES = ["biscuit"]

BiscuitVolume = biscuit_ns.class_("BiscuitVolume", number.Number, cg.Component)

CONF_VOLUME = "volume"

VOLUME_MIN = 0.0
VOLUME_MAX = 100.0
VOLUME_STEP = 1.0

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_BISCUIT_ID): cv.use_id(BiscuitComponent),
        cv.Required(CONF_VOLUME): number.number_schema(
            BiscuitVolume, icon="mdi:volume-vary"
        ),
    }
)


async def to_code(config):
    parent = await cg.get_variable(config[CONF_BISCUIT_ID])
    vol = await number.new_number(
        config[CONF_VOLUME],
        min_value=VOLUME_MIN,
        max_value=VOLUME_MAX,
        step=VOLUME_STEP,
    )
    await cg.register_component(vol, config[CONF_VOLUME])
    cg.add(vol.set_controller(parent))
    cg.add(parent.set_volume(vol))
