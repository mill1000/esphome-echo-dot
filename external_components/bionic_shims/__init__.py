"""Bionic compatibility shims for the biscuit host build.

The unit runs Android 7.1.2 (API 25); its bionic lacks a few symbols the
ESPHome host target assumes (see ``bionic_shims.c``). The component carries
no runtime behaviour — its sources are compiled into the daemon by the
writer's component-resource scan, which is exactly the hook we need.

Config: none (the bare key in dot.yaml is what puts this component in the
build).
"""

import esphome.config_validation as cv

CODEOWNERS = ["@biscuit"]
CONFIG_SCHEMA = cv.Schema({})
