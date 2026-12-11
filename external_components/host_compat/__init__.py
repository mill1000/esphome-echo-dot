"""Centralized host-only third-party library management for the biscuit build.

The OEM device's audio stack links against a handful of third-party C/C++
libraries (noise-c, sendspin-cpp, IXWebSocket, micro-flac, ArduinoJson). Their
git submodules live in ``host_compat/deps/`` (pinned by tag, see the repo
``.gitmodules``), and each has a thin ``library.json`` wrapper in
``host_compat/lib/`` that points at the submodule with a relative ``srcDir``
(no symlinks, so the tree is plain and portable).

The set of libraries is declared once in dot.yaml::

    host_compat:
      libraries:
        - sendspin-cpp
        - ixwebsocket
        - esphome/noise-c

Every listed library is added to the build and becomes available to all
components for linking. Consuming components (``sendspin``, the stock
``noise``) simply use them; they do not add them themselves.

``esphome/noise-c`` is registered under the *full* name the stock ``noise``
component requests (``cg.add_library("esphome/noise-c", ...)``).
``CORE.add_library`` keys the library store by short name and, on a
reconcile, lets the entry carrying a repository win over the bare registry
version — so the stock component builds against our full-table noise-c with
no ``noise/`` override.

The component is imported on demand via the external_components meta finder
(``components: all``); the bare ``host_compat:`` key in dot.yaml is what puts it
in the build.
"""

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.core import CORE
from esphome.types import ConfigType

DOMAIN = "host_compat"
CONF_LIBRARIES = "libraries"

# Library name -> directory (relative to host_compat/) holding its library.json.
# ``deps/*`` are the raw submodules (ArduinoJson ships its own manifest);
# ``lib/*`` are our wrappers that point back into ``deps/*``.
_LIBS = {
    "ArduinoJson": "deps/ArduinoJson",
    "esp-audio-libs": "lib/esp-audio-libs",
    "esp-micro-speech-features": "lib/esp-micro-speech-features",
    "esp-tflite-micro": "lib/esp-tflite-micro",
    "ixwebsocket": "lib/ixwebsocket",
    "micro-ogg-demuxer": "lib/micro-ogg-demuxer",
    "micro-flac": "lib/micro-flac",
    "sendspin-cpp": "lib/sendspin",
    "esphome/noise-c": "lib/noise-c",
}

CONFIG_SCHEMA = cv.Schema(
    {cv.Required(CONF_LIBRARIES): cv.ensure_list(cv.one_of(*_LIBS))}
)


async def to_code(config: ConfigType) -> None:
    # Include FreeRTOS compat headers
    shim_dir = CORE.config_dir / "external_components" / "host_compat"
    cg.add_build_flag(f"-I{shim_dir}")
    cg.add_build_flag(f"-include {shim_dir / 'freertos' / 'FreeRTOS.h'}")

    # Add libraries
    for name in config[CONF_LIBRARIES]:
        repo = f"file://{CORE.config_dir / 'external_components' / 'host_compat' / _LIBS[name]}"
        cg.add_library(name, None, repository=repo)
