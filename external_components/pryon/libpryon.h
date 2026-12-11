#pragma once

// Binding declarations for the OEM Pryon wake engine (libpryon.so) on the
// Echo Dot Gen 2 (biscuit_puffin), derived by reverse engineering the device
// libraries themselves (Ghidra analysis of libpryon.so 2.41.11 and
// libWakeWordManager.so).
//
// The library is a process-wide singleton C API: there is no init call and no
// handle threading — every entry point takes decoder/model-set ids as strings
// and dispatches through one internal engine object. Every exported wrapper
// returns 0 on success and 1 if the underlying C++ call threw.
//
// The functions are resolved with dlopen/dlsym at runtime (see pryon.cpp);
// the OEM library ships in /system/lib on the device and is never bundled.

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Logging callback. Level: 1..5 (the OEM WakeWordManager maps 1-2 to debug,
// 3 to info, 4 to warning, 5 to error). category is a subsystem name, message
// the log line. Called on the engine thread.
typedef void (*PryonLoggingCallback)(int level, const char *category, const char *message);

// Enumerated-result callback. decoder_id is the id string passed to
// PryonDecoder_NewSpotterAudioDecoder; result points at engine-owned memory
// valid only for the duration of the call. Called on the engine thread.
typedef void (*PryonEnumeratedResultCallback)(const char *decoder_id, struct _PryonEnumeratedResult *result);

// _PryonEnumeratedResult — layout recovered from how the OEM
// WakeWordManager consumes it (wwm::PryonDecoder::setKeywordDetectionInfo in
// libWakeWordManager.so reads exactly these offsets). Fields the OEM client
// never reads are marked reserved; do not depend on them.
struct _PryonEnumeratedResult {
  uint32_t reserved_00;     // +0x00
  uint32_t reserved_04;     // +0x04
  uint64_t sample_index;    // +0x08  audio sample position (u64) at detection
  uint32_t reserved_10;     // +0x10
  uint32_t reserved_14;     // +0x14
  uint32_t reserved_18;     // +0x18
  const char *keyword;      // +0x1c  detected keyword, NUL-terminated (may be NULL)
  uint32_t reserved_20;     // +0x20
  uint32_t detection_type;  // +0x24  _PryonEnumeratedResult::DetectionEventType
  uint32_t metadata_size;   // +0x28  length of the metadata blob
  const char *metadata;     // +0x2c  JSON metadata (NULL when metadata_size == 0;
                            //         not necessarily NUL-terminated)
  uint8_t reserved_30[16];  // +0x30..0x3f
  uint64_t reserved_40;     // +0x40  second sample position (u64)
};  // total size 0x48

// Detection event type. The nested enum is named
// _PryonEnumeratedResult::DetectionEventType (typeinfo string present in
// libpryon.so); keyword-spotter debug strings name the kinds NORMAL,
// NEAR_MISS and ESCALATION, and an "InvalidDetectionEventType" exists.
// The OEM client treats results opaquely (it remaps the raw value without
// filtering), so the exact numeric mapping is not recovered here; the
// metadata JSON carries a named "wwDetectionType" field when a string form
// is needed. Treated as an opaque u32.

// Multichannel audio format (0x90 bytes).
// PryonDecoder_NewPryonMultichannelAudioFormat_Default fills it with
// {0, 16000, 16, 1, <32 static words>} — i.e. 16 kHz, 16-bit, mono plus an
// internal table — which matches the biscuit capture format exactly.
//
// Passed BY VALUE across the ABI: on ARM32 clang places the first word in r3
// and the remaining 0x8c bytes on the stack, with any following arguments
// after them (verified against the OEM caller and the NDK r30 codegen).
typedef struct {
  uint32_t w[36];  // 0x90 bytes
} PryonMultichannelAudioFormat;

// Register the logging callback. 0 = ok.
int PryonApi_SetLoggingCallback(PryonLoggingCallback callback);

// Register the enumerated-result callback. 0 = ok. Process-wide: one callback
// serves all decoders.
int PryonApi_SetEnumeratedResultCallback(PryonEnumeratedResultCallback callback);

// Create a model set from a manifest.
//   model_set_id  — client-chosen id, referenced when creating decoders
//   manifest_path — path to the ModelSetManifest json (e.g. pryon.manifest)
//   extra         — OEM client passes "" (validated as a string)
// 0 = ok.
int PryonModelSet_New(const char *model_set_id, const char *manifest_path, const char *extra);

// Fill a format struct with the library default (16 kHz / 16-bit / mono).
void PryonDecoder_NewPryonMultichannelAudioFormat_Default(PryonMultichannelAudioFormat *out);

// Create a keyword-spotter decoder.
//   decoder_id   — client-chosen id; echoed back in result callbacks
//   model_set_id — id from PryonModelSet_New
//   decoder_type — "pryon" (the OEM client also uses "pryon_playback" for a
//                  second, playback-side decoder; one is enough here)
//   fmt          — audio format, by value (see ABI note above)
//   config_json  — decoder config, e.g.
//     {"keyword":{"enabled-keyword-list":["ALEXA","STOP"],"sensitivityValue":0}}
//     sensitivityValue is an int in [-10, 10] (default 0).
// 0 = ok.
int PryonDecoder_NewSpotterAudioDecoder(const char *decoder_id, const char *model_set_id, const char *decoder_type,
                                        PryonMultichannelAudioFormat fmt, const char *config_json);

// Push captured audio (16-bit mono, engine sample rate) for later analysis.
//   decoder_id   — decoder to feed
//   reserved     — ignored by the library (verified in the export wrapper)
//   index_lo/hi  — u64 running sample index; the engine uses it to track
//                  continuity/backlog (the OEM client keeps a monotonic
//                  counter per decoder)
//   samples      — interleaved int16 samples
//   sample_count — number of samples (not bytes)
// 0 = ok.
int PryonDecoder_PushAudioEventSamples(const char *decoder_id, uint32_t reserved, uint32_t index_lo, uint32_t index_hi,
                                       const int16_t *samples, uint32_t sample_count);

// Delete every decoder in the engine (no arguments). The OEM client calls
// this when reloading model sets. Safe when no decoders exist.
// 0 = ok.
int PryonDecoder_DeleteAllDecoders(void);

#ifdef __cplusplus
}  // extern "C"
#endif
