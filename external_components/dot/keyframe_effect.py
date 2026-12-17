"""Keyframe animation effect for addressable LED lights.

An animation is described in YAML as a list of frames. Each frame carries a
duration plus one of two payloads, both written as hex strings:

- ``mask``:   24 hex characters -- 12 x 2-digit per-segment brightness (0-255).
              Drawn tinted with the light's current colour, so the animation
              follows the user's ring colour/brightness.
- ``colors``: 72 hex characters -- 12 x 6-digit per-segment RGB (RRGGBB).
              Drawn as-is, for animations that need their own palette.

A frame must use exactly one of the two. The hex-string form lets a frame be a
literal copy of the ring's frame format (and tolerates ``#``/spaces/commas for
pasting). Frames are baked into a flash table at compile time and played by a
generic effect.

Playback options:

- ``loop``: wrap around at the end (default).
- ``reverse``: play the frame table backward.
- ``mirror``: reflect each frame's segments spatially about the axis through
  segment 0 (the ring's top) and segment 6 (segment i drawn from segment
  (12 - i) % 12), so segment 0 is a fixed point.
- ``interpolate``: glide between consecutive frames instead of stepping
"""

import esphome.codegen as cg
from esphome.components import light
from esphome.components.light.effects import register_addressable_effect
import esphome.config_validation as cv
from esphome.const import CONF_NAME

CODEOWNERS = ["@local"]
DEPENDENCIES = ["light"]

keyframe_ns = cg.esphome_ns.namespace("keyframe_effect")

# The light component does not re-export AddressableLightEffect, so rebuild the
# class reference from the shared light namespace (same form types.py uses).
AddressableLightEffect = light.light_ns.class_(
    "AddressableLightEffect", light.LightEffect
)
KeyframeEffectFrame = keyframe_ns.struct("KeyframeEffectFrame")
KeyframeLightEffect = keyframe_ns.class_("KeyframeLightEffect", AddressableLightEffect)

CONF_KEYFRAME = "keyframe"
CONF_FRAMES = "frames"
CONF_TIME = "time"
CONF_MASK = "mask"
CONF_COLORS = "colors"
CONF_LOOP = "loop"
CONF_REVERSE = "reverse"
CONF_MIRROR = "mirror"
CONF_INTERPOLATE = "interpolate"

RING_SEGMENTS = 12
# Payload sizes in bytes: brightness is one byte per segment, RGB is three.
MASK_BYTES = RING_SEGMENTS
COLOR_BYTES = RING_SEGMENTS * 3


def _hex_string(byte_count, what):
    """Build a validator for a hex string encoding exactly ``byte_count`` bytes.

    Returns a validator (usable directly as a schema value) that accepts the
    hex string, tolerates ``#``/spaces/commas/underscores so a ring frame can be
    pasted verbatim, normalises to upper case, and rejects a wrong length or any
    non-hex character with a clear message.
    """

    def validate(value):
        value = cv.string_strict(value)
        cleaned = (
            value.replace("#", "").replace(" ", "").replace(",", "").replace("_", "")
        )
        need = byte_count * 2
        if len(cleaned) != need:
            raise cv.Invalid(
                f"{what} must be {need} hex characters "
                f"({byte_count} bytes); got {len(cleaned)}"
            )
        try:
            int(cleaned, 16)
        except ValueError:
            raise cv.Invalid(
                f"{what} must contain only hexadecimal characters"
            ) from None
        return cleaned.upper()

    return validate


MASK_SCHEMA = _hex_string(MASK_BYTES, "mask")
COLORS_SCHEMA = _hex_string(COLOR_BYTES, "colors")


def _exactly_one_payload(frame):
    """A frame needs exactly one of ``mask`` / ``colors`` (not both, not none)."""
    if (CONF_MASK in frame) == (CONF_COLORS in frame):
        raise cv.Invalid("keyframe needs exactly one of 'mask' or 'colors'")
    return frame


FRAME_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.Required(CONF_TIME): cv.positive_time_period_milliseconds,
            cv.Optional(CONF_MASK): MASK_SCHEMA,
            cv.Optional(CONF_COLORS): COLORS_SCHEMA,
        }
    ),
    _exactly_one_payload,
)

EFFECT_SCHEMA = {
    cv.Required(CONF_FRAMES): cv.All(cv.ensure_list(FRAME_SCHEMA), cv.Length(min=1)),
    cv.Optional(CONF_LOOP, default=True): cv.boolean,
    # Play the frame table backward (reverse playback order)
    cv.Optional(CONF_REVERSE, default=False): cv.boolean,
    # Reflect each frame's segments spatially
    cv.Optional(CONF_MIRROR, default=False): cv.boolean,
    # Glide between consecutive frames instead of stepping
    cv.Optional(CONF_INTERPOLATE, default=False): cv.boolean,
}


def _interpolate_same_mode(config):
    """``interpolate`` lerps between consecutive frames; mixing a brightness
    mask with an RGB frame would lerp a level against a colour triple, which
    is never what the author meant -- require every frame to agree on one
    payload type when interpolation is on."""
    if config.get(CONF_INTERPOLATE, False):
        modes = {CONF_MASK in frame for frame in config[CONF_FRAMES]}
        if len(modes) > 1:
            raise cv.Invalid(
                "interpolate: every frame must use the same payload -- all 'mask' or all 'colors'"
            )
    return config


def _frame_payload(frame):
    """Return ``(mode, data)`` for one frame: ``data`` is 3 bytes per segment.

    Brightness mode packs the level into ``data[i*3]`` (the other two bytes are
    unused); colour mode packs R, G, B into ``data[i*3 .. i*3+2]``. The mode
    constant matches ``KEYFRAME_MODE_*`` in keyframe_effect.h.
    """
    data = []
    if CONF_MASK in frame:
        for i in range(RING_SEGMENTS):
            data.extend([int(frame[CONF_MASK][i * 2 : i * 2 + 2], 16), 0, 0])
        return 0, data  # KEYFRAME_MODE_BRIGHTNESS
    for i in range(RING_SEGMENTS):
        rgb = int(frame[CONF_COLORS][i * 6 : i * 6 + 6], 16)
        data.extend([(rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF])
    return 1, data  # KEYFRAME_MODE_COLOR


@register_addressable_effect(
    CONF_KEYFRAME,
    KeyframeLightEffect,
    "Keyframe",
    EFFECT_SCHEMA,
    _interpolate_same_mode,
)
async def keyframe_effect_to_code(config, effect_id):
    var = cg.new_Pvariable(effect_id, config[CONF_NAME])
    # positive_time_period_milliseconds validates to a TimePeriodMilliseconds
    # object, not an int -- .total_milliseconds is the integer millisecond count,
    # the same value cpp_generator's safe_exp emits for a TimePeriod
    # (IntLiteral(int(total_milliseconds))). The C++ frame stores ms.
    frames = []
    for frame in config[CONF_FRAMES]:
        mode, data = _frame_payload(frame)
        frames.append(
            cg.StructInitializer(
                KeyframeEffectFrame,
                ("duration", int(frame[CONF_TIME].total_milliseconds)),
                ("mode", mode),
                ("data", cg.ArrayInitializer(*data)),
            )
        )
    table = cg.shared_progmem_array(
        "keyframe_frames", KeyframeEffectFrame, cg.ArrayInitializer(*frames)
    )
    cg.add(var.set_frames(table, len(frames)))
    cg.add(var.set_loop(config[CONF_LOOP]))
    cg.add(var.set_reverse(config[CONF_REVERSE]))
    cg.add(var.set_mirror(config[CONF_MIRROR]))
    cg.add(var.set_interpolate(config[CONF_INTERPOLATE]))
    return var
