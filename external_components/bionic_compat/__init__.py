"""Bionic compatibility for the biscuit host build.

The unit's bionic lacks pthread_getname_np, which ESPHome's host logger calls.

Config: none (the bare key in dot.yaml is what puts this component in the
build).
"""

from pathlib import Path

import esphome.codegen as cg
import esphome.config_validation as cv

CODEOWNERS = ["@qwen3.8-pi"]
CONFIG_SCHEMA = cv.Schema({})

COMPAT_HEADER = str(Path(__file__).resolve().parent.joinpath("bionic_compat.h"))


async def to_code(config):
    cg.add_build_flag(f"-include {COMPAT_HEADER}")
