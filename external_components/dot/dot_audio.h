#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"

#include "esphome/components/audio/audio.h"
#include "esphome/components/microphone/microphone.h"
#include "esphome/components/speaker/speaker.h"

#include "libmixer.h"

namespace esphome::dot {

class DotComponent;

static const char *const AUDIO_TAG = "oem_audio";

/// The OEM mixer client API lives in this system library (already loaded by the
/// `mixer` process and PuffinApp). We dlopen it and never touch ALSA directly.
static const char *const MIXER_LIB = "/system/lib/libmixerAPI.so";
/// The mixer (uid audio) reads a client's control file via group aipc (gid 2901);
/// the daemon must hold that group or the mixer cannot open the stream.
static const gid_t AIPC_GID = 2901;
/// AFE-processed capture (echo-cancelled, beamformed, VAD): 16 kHz mono s16.
static const char *const DEFAULT_CAPTURE_STREAM = "micAsr";
/// Main content playback path (TTS + media).
static const char *const DEFAULT_PLAYBACK_STREAM = "Music";
/// Consecutive failed capture reads before the stream is considered dead and
/// replaced. When the mixer is down/restarting, failed reads return promptly
/// (the library rejects immediately — the boot self-test reports
/// "0 frames (0 ms)"), so this trips well before a second of silence.
static constexpr uint32_t CAPTURE_FAIL_THRESHOLD = 4;
/// Minimum gap between recovery re-opens (a crash-looping mixer must not be
/// hammered with stream opens).
static constexpr int CAPTURE_REOPEN_BACKOFF_S = 3;

/// The resolved libmixerAPI symbols — the pointers dlsym fills in
/// (DotAudioComponent::mixer_load), covering what the capture/playback
/// paths need. Every member's type is derived from libmixer.h
/// (`decltype(&MixerOpenRecCh)` and friends), so a pointer can never carry a
/// signature that disagrees with the documented ABI; only the dlsym symbol
/// name beside it can, and that shows up as a null pointer, which loaded()
/// rejects. These are never linked against — the library is dlopen'ed at
/// runtime and is not in the build.
struct MixerApi {
  void *handle{nullptr};
  // capture
  decltype(&MixerOpenRecCh) open_rec{nullptr};
  decltype(&MixerGetBufRecTimed) get_buf_rec{nullptr};
  decltype(&MixerReleaseBufRec) release_buf_rec{nullptr};
  // playback
  decltype(&MixerOpenPlayAdv) open_play{nullptr};
  decltype(&MixerGetBufPlay) get_buf_play{nullptr};
  decltype(&MixerReleaseBufPlay) release_buf_play{nullptr};
  // playback buffer management (depth cap + instant stop). Optional: a library
  // without them degrades to the legacy deep-buffer behavior, not a failure.
  decltype(&MixerGetNumBytes) get_num_bytes{nullptr};
  decltype(&MixerFlush) flush{nullptr};
  decltype(&MixerGetUnderflowMs) underflow_ms{nullptr};
  // shared
  decltype(&MixerClose) close{nullptr};
  decltype(&MixerGetRate) get_rate{nullptr};
  decltype(&MixerGetNumCh) get_num_ch{nullptr};
  decltype(&MixerGetSampleSizeBits) get_bits{nullptr};
  bool loaded() const {
    return this->handle != nullptr && this->open_rec != nullptr && this->open_play != nullptr && this->close != nullptr;
  }
};

/// Central OEM audio pipeline. Owns the mixer client and the two stream
/// handles (one capture, one playback), and exposes a small synchronous
/// read/write surface to the mic and speaker entities.
///
/// Device-agnostic: identical on biscuit and donut (same libmixerAPI.so, same
/// AFE capture stream, same Music playback stream). The OEM master volume is
/// driven straight through audiod (see common.h), so this component has no
/// dependency on a device layer.
class DotAudioComponent final : public Component {
 public:
  void set_capture_stream(const std::string &s) { this->capture_stream_ = s; }
  void set_playback_stream(const std::string &s) { this->playback_stream_ = s; }
  /// Playback (Music) stream format. 48 kHz stereo s16.
  void set_playback_sample_rate(uint32_t r) { this->playback_rate_ = r; }
  void set_playback_num_channels(uint8_t c) { this->playback_channels_ = c; }
  /// Cap on how deep the OEM playback buffer may run, in ms (0 = no cap).
  /// The Music stream's hardware path absorbs a deep burst before it starts
  /// draining (measured on-device: 16 slots / ~800 ms), which lands the duck
  /// late and makes stop/pause drain slowly. Capping the queued depth keeps
  /// both snappy; the writer thread paces itself against playback_buffered_bytes().
  void set_buffer_duration(uint32_t ms) { this->buffer_duration_ms_ = ms; }

  float get_setup_priority() const override { return setup_priority::DATA; }
  void setup() override;
  void dump_config() override;

  /// Capture (micAsr) format: fixed by the AFE (16 kHz mono s16).
  audio::AudioStreamInfo capture_info() const { return audio::AudioStreamInfo(16, 1, 16000); }
  /// Playback (Music) stream format.
  audio::AudioStreamInfo playback_info() const {
    return audio::AudioStreamInfo(16, this->playback_channels_, this->playback_rate_);
  }

  // --- capture (read) surface, used by the mic ---
  /// Open the capture stream — fresh open and recovery share this one entry
  /// point. Reference-counted: when the stream is already open and healthy
  /// this takes another reference (a recovery call does not — its consumer
  /// already holds one). When the stream is closed, or the live handle is
  /// failing reads because the mixer restarted and invalidated it (see
  /// CAPTURE_FAIL_THRESHOLD), the handle is replaced. Recovery attempts are
  /// rate-limited to one per CAPTURE_REOPEN_BACKOFF_S so a crash-looping mixer
  /// isn't spammed; a fresh consumer open always tries. Every successful
  /// open must be paired with a capture_close(). Returns true when the
  /// stream is open afterwards.
  bool capture_open(bool force = false);
  /// Drop one reference; the underlying stream is only closed with the last one.
  void capture_close();
  /// Mark the live handle stale without closing it, so the next
  /// capture_open(true) replaces it via the reopen path instead of taking the
  /// healthy-stream fast path. Used when an external event is known to have
  /// torn the stream down (the mic gate does) but no failed read has revealed
  /// it yet — keeps a resume from burning reads (and the dead-stream warning)
  /// on a handle the mixer already discarded.
  void capture_invalidate();
  bool capture_is_open();
  /// Blocking read of one filled block. Returns bytes read (0 on timeout/stop).
  size_t capture_read(uint8_t *buf, size_t max_len);

  // --- playback (write) surface, used by the speaker ---
  bool playback_open();
  void playback_close();
  bool playback_is_open() const { return this->play_handle_ != nullptr; }
  /// Blocking write of len bytes (paces to real time via the mixer slot wait).
  /// Returns bytes written.
  size_t playback_write(const uint8_t *buf, size_t len);
  /// Bytes of audio currently queued in the OEM (committed, not yet played).
  /// 0 when the stream is closed or the query is unavailable.
  size_t playback_buffered_bytes();
  /// Depth cap in bytes for playback_buffered_bytes() (0 = no cap).
  size_t playback_buffer_cap_bytes() const;
  /// Discard all queued OEM audio so a stop is instant (no-op if closed).
  void playback_flush();
  /// DSP-side underflow counter for the playback stream (units per the OEM;
  /// the speaker diffs it and logs increases). -1 when unavailable.
  int playback_underflow_ms();

  /// Master speaker volume (0..1) → audiod MainVolume (0..100).
  void set_master_volume(float volume);

 protected:
  bool mixer_load();
  void adopt_aipc_group();
  void capture_self_test();

  MixerApi api_;
  std::string capture_stream_{DEFAULT_CAPTURE_STREAM};
  std::string playback_stream_{DEFAULT_PLAYBACK_STREAM};
  uint32_t playback_rate_{48000};
  uint8_t playback_channels_{2};
  /// See set_buffer_duration(). Default keeps the OEM queue shallow by default.
  uint32_t buffer_duration_ms_{200};

  MixerDataTrans *rec_handle_{nullptr};
  MixerDataTrans *play_handle_{nullptr};
  std::atomic<bool> capture_stopping_{false};
  /// Guards rec_handle_/capture_refs_ (and serialises reads against open/close).
  std::mutex capture_mu_;
  uint32_t capture_refs_{0};
  /// Recovery state (guarded by capture_mu_): consecutive failed reads on the
  /// live handle, and the earliest time the next reopen attempt may run.
  uint32_t capture_fail_count_{0};
  std::chrono::steady_clock::time_point capture_reopen_next_{};
};

/// The OEM microphone: reads the AFE-processed capture (micAsr) on a dedicated
/// thread and publishes it to ESPHome's mic data callbacks.
class DotAudioMic final : public microphone::Microphone, public Component {
 public:
  void set_parent(DotAudioComponent *parent) { this->parent_ = parent; }
  /// Optional mic-gate query target (the device controller, wired by the
  /// platform). When set and its ``mic_muted()`` is true, the capture thread
  /// stops reading and publishing so the downstream wake engine starves and
  /// idles instead of burning ~35% of a core processing silence while the mic
  /// is gated (measured; see PROFILE.md). Null = never pause.
  void set_controller(DotComponent *c) { this->controller_ = c; }
  float get_setup_priority() const override { return setup_priority::DATA; }
  void setup() override;
  void start() override;
  void stop() override;

 protected:
  void capture_thread_main();

  DotAudioComponent *parent_{nullptr};
  DotComponent *controller_{nullptr};
  std::thread capture_thread_;
  std::atomic<bool> running_{false};
  std::atomic<bool> stopping_{false};
};

/// The OEM Music stream speaker: the mixer's output. Buffers incoming PCM and
/// writes full blocks to the hardware playback stream.
class DotSpeaker final : public speaker::Speaker, public Component {
 public:
  void set_parent(DotAudioComponent *parent) { this->parent_ = parent; }
  float get_setup_priority() const override { return setup_priority::DATA; }
  void setup() override {}
  void loop() override;
  void start() override;
  void stop() override;
  void finish() override;
  size_t play(const uint8_t *data, size_t length) override;
  bool has_buffered_data() const override;

  /// The mixer reports playback progress here.
  void notify_frames_played(uint32_t frames, int64_t timestamp) {
    this->audio_output_callback_.call(frames, timestamp);
  }

  /// Entity volume = the OEM master (audiod MainVolume).
  void set_volume(float volume) override;

 protected:
  std::atomic<bool> start_requested_{false};
  std::atomic<bool> stop_requested_{false};
  void do_start_();
  void do_stop_();

  void ensure_ring_();
  void writer_thread_main_();

  DotAudioComponent *parent_{nullptr};
  std::vector<uint8_t> ring_;
  size_t ring_head_{0};
  size_t ring_tail_{0};
  size_t ring_used_{0};
  mutable std::mutex ring_mu_;
  std::condition_variable ring_cv_;
  std::thread writer_thread_;
  bool writer_running_{false};
  /// Deadline schedule: wall-clock time when the most recent block finishes
  /// "playing". The mixer paces block consumption at real time, so each block
  /// completes one block-duration after the previous. Used for completion-time
  /// progress reporting (submit-time reporting breaks sync-task accounting).
  int64_t play_finish_us_{0};
  // Underflow diagnostics (reset each run; logged, see writer_thread_main_).
  /// Last sampled MixerGetUnderflowMs (-1 = never/unavailable); deltas are
  /// accumulated into oem_underflow_total_ms_ for the log line.
  int oem_underflow_ms_{-1};
  int oem_underflow_total_ms_{0};
};

}  // namespace esphome::dot