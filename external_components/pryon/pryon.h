#pragma once

// Host port: this component is device-only (OEM Pryon engine on the biscuit
// daemon); there is no ESP32 build of it, so no USE_ESP32 guards.

#include "pryon_api.h"

#include "esphome/components/microphone/microphone_source.h"

#include "esphome/core/automation.h"
#include "esphome/core/component.h"

#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace esphome::pryon {

// Binding to the OEM Pryon wake engine (libpryon.so), exposed to ESPHome as a
// second wake engine alongside micro_wake_word. The engine is a process-wide
// singleton: this component is single-instance (MULTI_CONF = False) and owns
// the library load, the result callback registration, one model set and one
// keyword-spotter decoder.
//
// Audio: the same AFE-processed 16 kHz mono s16 capture micro_wake_word uses
// (biscuit microphone), pushed straight into the engine from the capture
// callback. Detections arrive on the engine thread, are queued, and are fired
// on the main loop through the same Trigger<std::string> signal
// micro_wake_word uses — the wake word name is the payload.
//
// Lifecycle: start() creates the decoder (wake words + optional stop word),
// stop() deletes it. The model set is created once and kept for the process
// lifetime. Only one engine should run at a time (the wake engine select in
// the config enforces mutual exclusion); each engine gates its own capture
// callback on its decoder state, so a stopped engine is inert.
class PryonWakeWord final : public Component {
 public:
  void setup() override;
  void loop() override;
  float get_setup_priority() const override;
  void dump_config() override;

  void start();
  void stop();

  bool is_running() const { return this->decoder_active_; }

  void set_microphone_source(microphone::MicrophoneSource *microphone_source) {
    this->microphone_source_ = microphone_source;
  }

  void set_model_dir(const std::string &model_dir) { this->model_dir_ = model_dir; }
  void set_model_set_id(const std::string &model_set_id) { this->model_set_id_ = model_set_id; }
  void set_decoder_id(const std::string &decoder_id) { this->decoder_id_ = decoder_id; }
  void set_wake_words(const std::vector<std::string> &wake_words) { this->wake_words_ = wake_words; }
  void set_stop_word(const std::string &stop_word) { this->stop_word_ = stop_word; }
  void set_sensitivity(int sensitivity) { this->sensitivity_ = sensitivity; }

  /// @brief Registers one entry of the configurable sensitivity mapping: a
  /// wake-word-sensitivity option name -> a Pryon sensitivityValue. See
  /// sensitivity_levels in the component config.
  void add_sensitivity_level(const std::string &name, int value) { this->sensitivity_levels_[name] = value; }

  /// @brief Applies a named sensitivity level (looked up in the mapping built
  /// by add_sensitivity_level). If the engine is running, the decoder is
  /// rebuilt with the new value; otherwise it is stored for the next start().
  /// Unknown names are ignored (the current sensitivity is kept).
  void set_sensitivity_level(const std::string &name);

  /// @brief Sets the active wake word list at runtime (the engine-scoped wake
  /// word select calls this). If the engine is running, the decoder is rebuilt
  /// with the new list; if it is not running, the list is stored for the next
  /// start(). The stop word (when set and enabled) is always appended.
  void set_wake_words_runtime(const std::vector<std::string> &wake_words);

  /// @brief Enables or disables the stop word at runtime (the assistant layer
  /// gates it on playback, mirroring micro_wake_word's enable/disable_model
  /// for the stop model). Rebuilds the decoder when the engine is running.
  void set_stop_word_enabled(bool enabled);

  Trigger<std::string> *get_wake_word_detected_trigger() { return &this->wake_word_detected_trigger_; }

 protected:
  microphone::MicrophoneSource *microphone_source_{nullptr};
  Trigger<std::string> wake_word_detected_trigger_;

  std::string model_dir_{"/system/local/models/keyword/en-US/ALEXA"};
  std::string model_set_id_{"dot_pryon_model_set"};
  std::string decoder_id_{"dot_pryon_spotter"};
  std::vector<std::string> wake_words_{"ALEXA"};
  std::string stop_word_{"STOP"};
  int sensitivity_{0};
  // Configurable mapping: wake-word-sensitivity option name -> sensitivityValue.
  std::map<std::string, int> sensitivity_levels_;
  bool stop_word_enabled_{true};

  // Engine state. pryon_mutex_ serializes decoder create/delete against audio
  // pushes from the capture thread; decoder_active_ gates both.
  std::mutex pryon_mutex_;
  bool decoder_active_{false};
  bool model_set_ready_{false};
  bool library_ready_{false};
  uint64_t sample_index_{0};

  // Detections: engine thread produces, main loop consumes (loop()).
  struct DetectionEvent {
    std::string keyword;
    uint32_t detection_type;
    std::string metadata;  // debug only
  };
  std::mutex detection_mutex_;
  std::deque<DetectionEvent> detection_queue_;

  // Process-wide singleton hook: the C callbacks have no user context.
  static PryonWakeWord *s_instance_;

  // Resolved library entry points (dlsym in setup()).
  int (*fn_set_logging_callback_)(PryonLoggingCallback){nullptr};
  int (*fn_set_result_callback_)(PryonEnumeratedResultCallback){nullptr};
  int (*fn_model_set_new_)(const char *, const char *, const char *){nullptr};
  void (*fn_format_default_)(PryonMultichannelAudioFormat *){nullptr};
  int (*fn_new_spotter_)(const char *, const char *, const char *, PryonMultichannelAudioFormat, const char *){nullptr};
  int (*fn_push_samples_)(const char *, uint32_t, uint32_t, uint32_t, const int16_t *, uint32_t){nullptr};
  int (*fn_delete_all_)(void){nullptr};

  static void logging_callback_(int level, const char *category, const char *message);
  static void result_callback_(const char *decoder_id, _PryonEnumeratedResult *result);

  /// @brief dlopen libpryon.so and resolve every entry point. Idempotent.
  bool load_library_();
  /// @brief Create the model set from <model_dir>/pryon.manifest, once.
  bool ensure_model_set_();
  /// @brief Build the decoder config JSON from the current word list.
  std::string build_config_json_() const;
  /// @brief (Re)create the decoder with the current wake/stop words. Holds pryon_mutex_.
  bool create_decoder_();
  /// @brief Delete all decoders. Holds pryon_mutex_.
  void destroy_decoder_();
  /// @brief Push one capture chunk; gates on decoder state. Capture thread.
  void push_audio_(const int16_t *samples, size_t count);
};

}  // namespace esphome::pryon