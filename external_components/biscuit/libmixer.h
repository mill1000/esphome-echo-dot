#pragma once

// Binding declarations for the OEM mixer client library (libmixerAPI.so) on the
// Echo Dot Gen 2 (biscuit_puffin). This is the mixer client API — the only
// supported way to reach the audio pipeline on this unit: the library brokers
// every stream through the `mixer` daemon (uid audio), which owns the hardware
// and the AFE. We never touch ALSA directly, and the library is never bundled —
// it ships in /system/lib and is dlopen'ed at runtime (biscuit_audio.cpp).
//
// ABI evidence:
//   - symbol presence: `llvm-nm -D --defined-only libmixerAPI.so` exports every
//     name declared here (ARM32 Thumb, e.g. MixerOpenRecCh @0xd8c0,
//     MixerGetBufRecTimed @0xe0d4, MixerOpenPlayAdv @0xc884);
//   - signatures: the probes that proved the pipeline end-to-end
//     (references/device_libs/mic_test.c, play_test.c) resolved these exact
//     prototypes through dlsym and drove real capture/playback with them.
//
// The library exports more than we use (MixerOpenPlay, MixerGetBufRec,
// MixerGetBufPlayTimed, MixerGetBufRecTimed's non-Timed sibling,
// MixerGetBufSize, MixerPause/Drain/Flush/Resume, MixerSetupAsyncCallbacks,
// MixerMultiChannelAsrSetup, ...). Only the entry points the daemon actually
// calls are declared — adding one here means the daemon calls it.
//
// Declarations only. Nothing here is linked against libmixerAPI.so: the
// prototypes exist so the call sites are type-checked and the ABI is recorded,
// and the resolved function pointers are obtained by dlsym (see MixerApi in
// biscuit_audio.h, which derives every pointer type from these declarations).
// The exported symbol name is identical to the declared name for each entry
// point, so the dlsym string in mixer_load() is the only thing that can drift
// from the declaration; a mismatch surfaces as a null pointer, which
// MixerApi::loaded() rejects.

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// The stream handle every other call takes. Opaque — the client only ever
// passes it back. The library's own name for it is `DataTrans`; MixerDataTrans
// keeps the handle from being confused with an arbitrary void*.
typedef struct MixerDataTrans MixerDataTrans;

// --- capture (read path) ---------------------------------------------------

// Open a capture stream by name with an explicit channel count. Returns NULL if
// the mixer rejects it (unknown name, or a name/channel combination the
// strcmp chain in the library does not accept).
//
// Known names: "micAsr" (1 ch — the AFE output: echo-cancelled, beamformed,
// VAD-gated; this is the capture target), "micMultiChAsr" (2 ch), "ASR_out",
// "loopback" (a playback monitor). MixerOpenRec is the 1-channel wrapper we do
// not use, since it hides the channel count.
//
// Opening creates the client control file /data/mixer_streams/<name>; the mixer
// reads it through the client's supplementary group aipc (gid 2901), so the
// calling process must adopt that gid first (AIPC_GID, biscuit_audio.h) or the
// open fails with "AddStream: Failed to open".
MixerDataTrans *MixerOpenRecCh(const char *name, int num_channels);

// Fetch one filled capture block. Blocks up to ~1500 ms for a block; returns the
// buffer pointer (owned by the library — copy before releasing), sets *status
// (0 = ok) and *size (bytes available). timestamps is a two-word array the
// library fills with the block's timing; the daemon does not use it.
//
// Every block must be paired with MixerReleaseBufRec() before the next call.
void *MixerGetBufRecTimed(MixerDataTrans *handle, int *status, uint32_t *size, uint32_t *timestamps);

// Release one fetched block. 0 = ok.
int MixerReleaseBufRec(MixerDataTrans *handle);

// --- playback (write path) -------------------------------------------------

// Open a playback stream. rate must be 4000..96000, num_channels 1..50, bits 16
// or 32; flags is unused (the daemon passes 0). Returns NULL if the mixer
// rejects it.
//
// Known names: "WHA", "Voip", "LineIn", and the default "Music" — the main
// content path (TTS + media), which is what this daemon writes. Block size is
// per-name and per-format; "Music" at 48 kHz stereo s16 is the media format.
//
// Playing through the mixer rather than ALSA is what keeps the OEM pipeline
// intact: the AFE takes the playback as its echo reference and cancels it out
// of the capture.
MixerDataTrans *MixerOpenPlayAdv(int rate, int num_channels, uint32_t bits, uint32_t flags, const char *name);

// Fetch one writable playback slot. Blocks up to ~1500 ms for a slot; returns
// the buffer pointer (write into it), sets *status (0 = ok) and *size (writable
// bytes). The daemon fills size bytes and commits with MixerReleaseBufPlay.
void *MixerGetBufPlay(MixerDataTrans *handle, int *status, uint32_t *size);

// Commit one written slot, telling the mixer how many bytes were actually
// written. 0 = ok.
int MixerReleaseBufPlay(MixerDataTrans *handle, uint32_t written_bytes);

// Bytes of committed audio the mixer has not played out yet — the occupancy of
// the playback queue. Verified on-device (references/device_libs/depth_test.c):
// it rises by one slot per MixerReleaseBufPlay and falls as the DSP consumes
// it, so it is a true depth query. The daemon uses it to cap how deep the OEM
// buffer is allowed to run (BiscuitAudioComponent::playback_buffered_bytes).
uint32_t MixerGetNumBytes(MixerDataTrans *handle);

// Discard every committed-but-unplayed slot and return the stream to an empty,
// writable state without closing it. Verified on-device
// (references/device_libs/flush_test.c): occupancy drops to 0 immediately and
// subsequent MixerGetBufPlay/MixerReleaseBufPlay keep working. Used for an
// instant stop instead of draining the queue at real time
// (BiscuitAudioComponent::playback_flush).
int MixerFlush(MixerDataTrans *handle);

// Milliseconds of playback underflow the DSP has seen on this stream. Sampled
// by references/device_libs/depth_test.c (stayed 0 through fill/drain cycles);
// the daemon reads it after every block commit and logs increases
// (BiscuitAudioComponent::playback_underflow_ms). Treat the units as
// "whatever the OEM counts" — a monotone counter we diff, not a calibration.
int MixerGetUnderflowMs(MixerDataTrans *handle);

// --- shared ----------------------------------------------------------------

// Close a stream (capture or playback). Releases the control file and the
// stream on the mixer side; the OEM log confirms the HAL close
// ("Mixer_InputHal:Close:Closing <name>").
void MixerClose(MixerDataTrans *handle);

// Stream properties, valid after a successful open: sample rate (Hz), channel
// count, sample size in bits.
int MixerGetRate(MixerDataTrans *handle);
int MixerGetNumCh(MixerDataTrans *handle);
int MixerGetSampleSizeBits(MixerDataTrans *handle);

#ifdef __cplusplus
}  // extern "C"
#endif