from esphome import automation
import esphome.codegen as cg
from esphome.components import microphone
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_MICROPHONE
from esphome.types import ConfigType

AUTO_LOAD = []
CODEOWNERS = []
DEPENDENCIES = ["microphone"]
# The Pryon engine is a process-wide singleton (one libpryon.so, one result
# callback, one model set); the component enforces a single instance at
# runtime as well.
MULTI_CONF = False

DOMAIN = "pryon"

CONF_MODEL_DIR = "model_dir"
CONF_MODEL_SET_ID = "model_set_id"
CONF_DECODER_ID = "decoder_id"
CONF_WAKE_WORDS = "wake_words"
CONF_STOP_WORD = "stop_word"
CONF_SENSITIVITY = "sensitivity"
CONF_SENSITIVITY_LEVELS = "sensitivity_levels"
CONF_ON_WAKE_WORD_DETECTED = "on_wake_word_detected"

# The OEM keyword model set shipped on the device (biscuit_puffin):
# /system/local/models/keyword/en-US/ALEXA supports ALEXA (wake) and STOP
# (the OEM wake-cancellation keyword).
DEFAULT_MODEL_DIR = "/system/local/models/keyword/en-US/ALEXA"
DEFAULT_WAKE_WORDS = ["ALEXA"]
DEFAULT_STOP_WORD = "STOP"

pryon_ns = cg.esphome_ns.namespace("pryon")
PryonWakeWord = pryon_ns.class_("PryonWakeWord", cg.Component)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(PryonWakeWord),
        cv.Optional(CONF_MICROPHONE, default={}): microphone.microphone_source_schema(
            min_bits_per_sample=16,
            max_bits_per_sample=16,
            min_channels=1,
            max_channels=1,
        ),
        cv.Optional(CONF_MODEL_DIR, default=DEFAULT_MODEL_DIR): cv.string,
        cv.Optional(CONF_MODEL_SET_ID, default="dot_pryon_model_set"): cv.string,
        cv.Optional(CONF_DECODER_ID, default="dot_pryon_spotter"): cv.string,
        cv.Optional(CONF_WAKE_WORDS, default=DEFAULT_WAKE_WORDS): cv.ensure_list(
            cv.string
        ),
        # The OEM stop keyword: detected like any other word and fired through
        # the same trigger; the assistant layer gates it on playback (the
        # config enables/disables it at runtime via set_stop_word_enabled).
        # Empty string disables it.
        cv.Optional(CONF_STOP_WORD, default=DEFAULT_STOP_WORD): cv.string,
        # Pryon wake sensitivity, int in [-10, 10] (0 = model default; the
        # engine errors outside this range).
        cv.Optional(CONF_SENSITIVITY, default=0): cv.int_range(min=-10, max=10),
        # Configurable mapping from the "Wake word sensitivity" select's option
        # names to a Pryon sensitivityValue ([-10, 10]; higher = more sensitive,
        # 0 = model default). Applied live via set_sensitivity_level(); the keys
        # must match the select's options.
        cv.Optional(CONF_SENSITIVITY_LEVELS, default={}): cv.Schema(
            {cv.string: cv.int_range(min=-10, max=10)}
        ),
        cv.Optional(CONF_ON_WAKE_WORD_DETECTED): automation.validate_automation(
            single=True
        ),
    }
)


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)

    mic_source = await microphone.microphone_source_to_code(config[CONF_MICROPHONE])
    cg.add(var.set_microphone_source(mic_source))

    cg.add(var.set_model_dir(config[CONF_MODEL_DIR]))
    cg.add(var.set_model_set_id(config[CONF_MODEL_SET_ID]))
    cg.add(var.set_decoder_id(config[CONF_DECODER_ID]))
    cg.add(var.set_wake_words(config[CONF_WAKE_WORDS]))
    cg.add(var.set_stop_word(config[CONF_STOP_WORD]))
    cg.add(var.set_sensitivity(config[CONF_SENSITIVITY]))

    for level_name, level_value in config[CONF_SENSITIVITY_LEVELS].items():
        cg.add(var.add_sensitivity_level(level_name, level_value))

    if CONF_ON_WAKE_WORD_DETECTED in config:
        await automation.build_automation(
            var.get_wake_word_detected_trigger(),
            [(cg.std_string, "wake_word")],
            config[CONF_ON_WAKE_WORD_DETECTED],
        )
