#include "pryon.h"

// Host port: device-only component, no USE_ESP32 guards (see pryon.h).

#include "esphome/core/application.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include <dlfcn.h>
#include <cstring>

namespace esphome::pryon {

ESPHOME_LOG_TAG(TAG, "pryon");

// The library is a process-wide singleton and the C callbacks carry no user
// context, so exactly one instance may own it.
PryonWakeWord *PryonWakeWord::s_instance_ = nullptr;

// dlopen search: the OEM library ships in /system/lib (already on the default
// search path for this process); the absolute path is a fallback.
static const char *const PRYON_SONAME = "libpryon.so";
static const char *const PRYON_ABSPATH = "/system/lib/libpryon.so";

namespace {

// Log levels as used by the OEM WakeWordManager: 1-2 debug, 3 info, 4 warn,
// 5 error (verified in wwm::Pryon::pryonLoggingCallback).
void log_pryon(int level, const std::string &category, const std::string &message) {
  const char *cat = category.empty() ? nullptr : category.c_str();
  switch (level) {
    case 1:
    case 2:
      ESP_LOGD(TAG, "%s: %s", cat ? cat : "pryon", message.c_str());
      break;
    case 3:
      ESP_LOGI(TAG, "%s: %s", cat ? cat : "pryon", message.c_str());
      break;
    case 4:
      ESP_LOGW(TAG, "%s: %s", cat ? cat : "pryon", message.c_str());
      break;
    default:
      ESP_LOGE(TAG, "%s: %s", cat ? cat : "pryon", message.c_str());
      break;
  }
}

// Join a string list for logging.
std::string join_words(const std::vector<std::string> &words) {
  std::string out;
  for (size_t i = 0; i < words.size(); i++) {
    if (i > 0)
      out += ", ";
    out += words[i];
  }
  return out;
}

// Minimal JSON string escaping (keywords and paths are config-controlled, but
// a stray quote must never break the decoder config).
void append_json_escaped(std::string &out, const std::string &in) {
  out += '"';
  for (char c : in) {
    switch (c) {
      case '"':
        out += "\\\"";
        break;
      case '\\':
        out += "\\\\";
        break;
      case '\n':
        out += "\\n";
        break;
      case '\r':
        out += "\\r";
        break;
      case '\t':
        out += "\\t";
        break;
      default:
        out += c;
        break;
    }
  }
  out += '"';
}

}  // namespace

float PryonWakeWord::get_setup_priority() const { return setup_priority::AFTER_CONNECTION; }

void PryonWakeWord::setup() {
  if (s_instance_ != nullptr) {
    ESP_LOGE(TAG, "Only one pryon instance is allowed (the engine is a process-wide singleton)");
    this->mark_failed();
    return;
  }
  s_instance_ = this;

  if (!this->load_library_()) {
    this->mark_failed();
    return;
  }

  // Process-wide callback registration (the engine is a singleton; wwm does
  // the same in its init()).
  if (this->fn_set_logging_callback_(PryonWakeWord::logging_callback_) != 0) {
    ESP_LOGE(TAG, "PryonApi_SetLoggingCallback failed");
    this->mark_failed();
    return;
  }
  if (this->fn_set_result_callback_(PryonWakeWord::result_callback_) != 0) {
    ESP_LOGE(TAG, "PryonApi_SetEnumeratedResultCallback failed");
    this->mark_failed();
    return;
  }

  this->library_ready_ = true;

  // Capture callback: runs on the capture thread; gated on decoder state so a
  // stopped engine is inert even while another engine owns the microphone.
  this->microphone_source_->add_data_callback([this](const microphone::AudioCapture &capture) {
    const int16_t *samples = reinterpret_cast<const int16_t *>(capture.data.data());
    this->push_audio_(samples, capture.data.size() / sizeof(int16_t));
  });
}

void PryonWakeWord::loop() {
  DetectionEvent event;
  bool got = false;
  {
    std::lock_guard<std::mutex> lk(this->detection_mutex_);
    if (!this->detection_queue_.empty()) {
      event = std::move(this->detection_queue_.front());
      this->detection_queue_.pop_front();
      got = true;
    }
  }
  while (got) {
    ESP_LOGD(TAG, "Pryon detection '%s' (type=%u, metadata=%s)", event.keyword.c_str(), event.detection_type,
             event.metadata.c_str());
    this->wake_word_detected_trigger_.trigger(event.keyword);

    // Pull the next queued event, if any (the engine thread may have added
    // more while we were away).
    got = false;
    std::lock_guard<std::mutex> lk(this->detection_mutex_);
    if (!this->detection_queue_.empty()) {
      event = std::move(this->detection_queue_.front());
      this->detection_queue_.pop_front();
      got = true;
    }
  }
}

void PryonWakeWord::dump_config() {
  ESP_LOGCONFIG(TAG, "Pryon wake engine (OEM):");
  ESP_LOGCONFIG(TAG, "  Model dir: %s", this->model_dir_.c_str());
  ESP_LOGCONFIG(TAG, "  Model set id: %s", this->model_set_id_.c_str());
  ESP_LOGCONFIG(TAG, "  Decoder id: %s", this->decoder_id_.c_str());
  ESP_LOGCONFIG(TAG, "  Wake words: %s", join_words(this->wake_words_).c_str());
  ESP_LOGCONFIG(TAG, "  Stop word: %s", this->stop_word_.empty() ? "(none)" : this->stop_word_.c_str());
  ESP_LOGCONFIG(TAG, "  Sensitivity: %d", this->sensitivity_);
}

bool PryonWakeWord::load_library_() {
  if (this->library_ready_)
    return true;

  void *lib = dlopen(PRYON_SONAME, RTLD_NOW | RTLD_LOCAL);
  if (lib == nullptr) {
    lib = dlopen(PRYON_ABSPATH, RTLD_NOW | RTLD_LOCAL);
  }
  if (lib == nullptr) {
    ESP_LOGE(TAG, "Failed to load %s: %s", PRYON_SONAME, dlerror());
    return false;
  }

  auto sym = [&lib](const char *name) { return dlsym(lib, name); };

  this->fn_set_logging_callback_ =
      reinterpret_cast<decltype(this->fn_set_logging_callback_)>(sym("PryonApi_SetLoggingCallback"));
  this->fn_set_result_callback_ =
      reinterpret_cast<decltype(this->fn_set_result_callback_)>(sym("PryonApi_SetEnumeratedResultCallback"));
  this->fn_model_set_new_ = reinterpret_cast<decltype(this->fn_model_set_new_)>(sym("PryonModelSet_New"));
  this->fn_format_default_ =
      reinterpret_cast<decltype(this->fn_format_default_)>(sym("PryonDecoder_NewPryonMultichannelAudioFormat_Default"));
  this->fn_new_spotter_ = reinterpret_cast<decltype(this->fn_new_spotter_)>(sym("PryonDecoder_NewSpotterAudioDecoder"));
  this->fn_push_samples_ =
      reinterpret_cast<decltype(this->fn_push_samples_)>(sym("PryonDecoder_PushAudioEventSamples"));
  this->fn_delete_all_ = reinterpret_cast<decltype(this->fn_delete_all_)>(sym("PryonDecoder_DeleteAllDecoders"));

  if (this->fn_set_logging_callback_ == nullptr || this->fn_set_result_callback_ == nullptr ||
      this->fn_model_set_new_ == nullptr || this->fn_format_default_ == nullptr || this->fn_new_spotter_ == nullptr ||
      this->fn_push_samples_ == nullptr || this->fn_delete_all_ == nullptr) {
    ESP_LOGE(TAG, "libpryon.so is missing required symbols");
    return false;
  }

  ESP_LOGI(TAG, "Loaded %s", PRYON_SONAME);
  return true;
}

void PryonWakeWord::logging_callback_(int level, const char *category, const char *message) {
  log_pryon(level, category ? category : "", message ? message : "");
}

void PryonWakeWord::result_callback_(const char *decoder_id, _PryonEnumeratedResult *result) {
  PryonWakeWord *self = s_instance_;
  if (self == nullptr || result == nullptr)
    return;

  DetectionEvent event;
  // The OEM client routes by decoder id; we own a single decoder, so accept
  // whatever the engine delivers and log the origin.
  if (decoder_id != nullptr && self->decoder_id_ != decoder_id) {
    ESP_LOGD(TAG, "Result from foreign decoder '%s' — ignoring", decoder_id);
    return;
  }
  if (result->keyword != nullptr) {
    event.keyword = result->keyword;
  } else {
    event.keyword = "(null)";
  }
  event.detection_type = result->detection_type;
  if (result->metadata != nullptr && result->metadata_size > 0) {
    // Metadata is a JSON blob, not necessarily NUL-terminated.
    event.metadata.assign(result->metadata, result->metadata_size);
  }

  {
    std::lock_guard<std::mutex> lk(self->detection_mutex_);
    self->detection_queue_.push_back(std::move(event));
  }
  App.wake_loop_threadsafe();
}

std::string PryonWakeWord::build_config_json_() const {
  std::string json = "{\"keyword\":{\"enabled-keyword-list\":[";
  bool first = true;
  auto append_word = [&json, &first](const std::string &word) {
    if (!first)
      json += ',';
    first = false;
    append_json_escaped(json, word);
  };
  for (const auto &word : this->wake_words_) {
    append_word(word);
  }
  if (!this->stop_word_.empty() && this->stop_word_enabled_) {
    append_word(this->stop_word_);
  }
  json += "],\"sensitivityValue\":";
  json += std::to_string(this->sensitivity_);
  json += "}}";
  return json;
}

bool PryonWakeWord::create_decoder_() {
  // Caller holds pryon_mutex_.
  if (!this->library_ready_)
    return false;

  if (!this->model_set_ready_) {
    const std::string manifest = this->model_dir_ + "/pryon.manifest";
    if (this->fn_model_set_new_(this->model_set_id_.c_str(), manifest.c_str(), "") != 0) {
      ESP_LOGE(TAG, "PryonModelSet_New failed for %s", manifest.c_str());
      return false;
    }
    this->model_set_ready_ = true;
    ESP_LOGI(TAG, "Created Pryon model set '%s' from %s", this->model_set_id_.c_str(), manifest.c_str());
  }

  PryonMultichannelAudioFormat fmt{};
  this->fn_format_default_(&fmt);

  const std::string config = this->build_config_json_();
  ESP_LOGD(TAG, "Creating spotter decoder '%s' with config %s", this->decoder_id_.c_str(), config.c_str());
  if (this->fn_new_spotter_(this->decoder_id_.c_str(), this->model_set_id_.c_str(), "pryon", fmt, config.c_str()) !=
      0) {
    ESP_LOGE(TAG, "PryonDecoder_NewSpotterAudioDecoder failed for '%s'", this->decoder_id_.c_str());
    return false;
  }

  this->sample_index_ = 0;
  this->decoder_active_ = true;
  return true;
}

void PryonWakeWord::destroy_decoder_() {
  // Caller holds pryon_mutex_.
  this->decoder_active_ = false;
  if (this->library_ready_) {
    this->fn_delete_all_();
  }
}

void PryonWakeWord::start() {
  if (!this->is_ready()) {
    ESP_LOGW(TAG, "Pryon wake engine can't start: the component has not been set up yet");
    return;
  }
  if (this->is_failed()) {
    ESP_LOGW(TAG, "Pryon wake engine has failed; check the setup logs");
    return;
  }

  std::lock_guard<std::mutex> lk(this->pryon_mutex_);
  if (this->decoder_active_) {
    ESP_LOGW(TAG, "Pryon wake engine is already running");
    return;
  }
  if (!this->create_decoder_()) {
    this->status_momentary_error(1000);
    return;
  }
  this->microphone_source_->start();
  ESP_LOGI(TAG, "Pryon wake engine started");
}

void PryonWakeWord::stop() {
  {
    std::lock_guard<std::mutex> lk(this->pryon_mutex_);
    if (!this->decoder_active_)
      return;
    this->destroy_decoder_();
  }
  this->microphone_source_->stop();
  ESP_LOGI(TAG, "Pryon wake engine stopped");
}

void PryonWakeWord::push_audio_(const int16_t *samples, size_t count) {
  if (count == 0 || samples == nullptr)
    return;
  std::lock_guard<std::mutex> lk(this->pryon_mutex_);
  if (!this->decoder_active_)
    return;
  const uint64_t index = this->sample_index_;
  this->fn_push_samples_(this->decoder_id_.c_str(), 0, static_cast<uint32_t>(index), static_cast<uint32_t>(index >> 32),
                         samples, static_cast<uint32_t>(count));
  this->sample_index_ = index + count;
}

void PryonWakeWord::set_wake_words_runtime(const std::vector<std::string> &wake_words) {
  if (wake_words == this->wake_words_) {
    ESP_LOGD(TAG, "Wake word list unchanged (%s) — keeping the current decoder", join_words(wake_words).c_str());
    return;
  }
  ESP_LOGI(TAG, "Wake words -> %s", join_words(wake_words).c_str());
  this->wake_words_ = wake_words;

  std::lock_guard<std::mutex> lk(this->pryon_mutex_);
  if (!this->decoder_active_)
    return;  // stored for the next start()
  this->destroy_decoder_();
  if (!this->create_decoder_()) {
    this->status_momentary_error(1000);
  }
}

void PryonWakeWord::set_stop_word_enabled(bool enabled) {
  if (enabled == this->stop_word_enabled_)
    return;
  this->stop_word_enabled_ = enabled;
  ESP_LOGD(TAG, "Stop word %s", enabled ? "enabled" : "disabled");

  std::lock_guard<std::mutex> lk(this->pryon_mutex_);
  if (!this->decoder_active_)
    return;  // applied at the next start()
  this->destroy_decoder_();
  if (!this->create_decoder_()) {
    this->status_momentary_error(1000);
  }
}

void PryonWakeWord::set_sensitivity_level(const std::string &name) {
  auto it = this->sensitivity_levels_.find(name);
  if (it == this->sensitivity_levels_.end()) {
    ESP_LOGW(TAG, "Unknown sensitivity level '%s' — keeping current (%d)", name.c_str(), this->sensitivity_);
    return;
  }
  if (it->second == this->sensitivity_) {
    ESP_LOGD(TAG, "Sensitivity level '%s' -> %d (unchanged)", name.c_str(), it->second);
    return;
  }
  ESP_LOGI(TAG, "Sensitivity -> '%s' (%d)", name.c_str(), it->second);
  this->sensitivity_ = it->second;

  std::lock_guard<std::mutex> lk(this->pryon_mutex_);
  if (!this->decoder_active_)
    return;  // applied at the next start()
  this->destroy_decoder_();
  if (!this->create_decoder_()) {
    this->status_momentary_error(1000);
  }
}

}  // namespace esphome::pryon