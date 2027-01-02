# Portable PCM/WAV Audio Processing and Bounded Playback Foundation

**Work item:** `BH-MEDIA-P1-003A`
**Status:** Host-verified library; native audio drivers and service integration are not implemented.
**Location:** `core/stacks/media/audio/` (implementation), `core/stacks/include/bharat/stacks/media/audio/` (public headers), `quality/tests/host/test_audio_*.c` (host tests).

## 1. Scope

This library is an architecture-independent audio foundation for desktop, mobile,
Smart TV, automotive infotainment, embedded and future hardware-accelerated audio
services. It provides:

- A bounded, incremental RIFF/WAVE decoder for 8-bit and 16-bit integer PCM,
  mono and stereo.
- A scalar, fixed-point PCM processing path: format conversion, mono/stereo
  conversion, Q16 volume, mute, saturating arithmetic, bounded mixing, and an
  optional linear sample-rate converter.
- A bounded playback state machine with a caller-owned PCM ring buffer.
- A minimal audio sink vtable and a deterministic simulated backend for host
  tests.

The library does not modify the scheduler, IPC, capability, memory/DMA,
filesystem, networking, compositor, USB mass-storage or image-decoding code.
It adds no syscalls, no ABI changes and no third-party dependencies.

## 2. Module layout

| Header | Implementation | Contents |
|---|---|---|
| `bh_audio_common.h` | - | Shared status codes, rate bounds and feature switches |
| `bh_pcm.h` | `bh_pcm.c` | PCM formats, conversion, mono/stereo, volume, mute, mixing, linear resampling |
| `bh_wav.h` | `bh_wav.c` | Streaming RIFF/WAVE decoder |
| `bh_audio_sink.h` | `bh_audio_sink.c` | Sink vtable, validating wrappers, simulated sink |
| `bh_audio_playback.h` | `bh_audio_playback.c` | Bounded ring playback engine and state machine |

The public API uses `bh_<subsystem>_<operation>()` functions, `bh_*_t` types and
`BH_*` constants, matching the repository naming convention.

## 3. WAV/PCM decoder

- Accepts only RIFF/WAVE with `fmt ` format tag 1 (uncompressed PCM),
  8 or 16 bits per sample, 1 or 2 channels, and sample rates from 8 kHz to
  192 kHz (including 16 kHz, 44.1 kHz and 48 kHz).
- Explicitly rejects float, A-law, mu-law, ADPCM, extensible, 24-bit, 32-bit,
  other channel counts and other bit depths with `BH_AUDIO_ERR_UNSUPPORTED`.
- Validates `block_align` and `byte_rate` against the declared format.
- Skips unknown chunks with RIFF word alignment (odd chunk sizes consume one
  pad byte).
- Streaming API: the caller supplies arbitrary input slices and a bounded S16
  output buffer. No input pointer is retained between calls. Headers, chunk
  bodies and frame bytes may be split at any byte boundary.
- Rejects bad magic, RIFF sizes smaller than 4, chunks extending past the RIFF
  boundary, `fmt ` bodies smaller than 16 bytes, duplicate `fmt ` chunks,
  `data` before `fmt `, data sizes not aligned to the frame size, missing pad
  bytes and truncated input.
- Endianness is handled byte-wise; input and output pointers may be unaligned.

`input_end=true` tells the decoder that no more input will arrive. If declared
headers, chunks or sample frames are incomplete at that point, the decoder
returns `BH_AUDIO_ERR_TRUNCATED` and latches the error state until
`bh_wav_decoder_reset()`.

## 4. Processing engine

All processing operates on interleaved signed 16-bit samples.

- **Conversion:** U8 (offset binary, 128 = silence) to S16 uses
  `(u8 - 128) * 256`. S16 to U8 uses `(s16 + 32768) >> 8`.
- **Mono to stereo:** duplicates each sample. **Stereo to mono:** averages
  left and right with truncation toward zero.
- **Volume:** fixed-point Q16 gain, unity = 65536, maximum = 4x. Products use a
  wider signed integer and saturate to the S16 range. Mute is a zero fill.
- **Mixing:** mixes up to `BH_PCM_MIX_MAX_STREAMS` (default 8) streams.
  `bh_pcm_mix_config_t.max_streams` sets a per-call limit. Each source is
  scaled by its own Q16 volume, summed and saturated. Shorter sources are
  zero-padded. Muted sources contribute silence. Channel mismatch, volume
  overflow and stream-count overflow reject the whole mix without writing
  partially mixed output.
- **Resampling (optional):** linear interpolation with a 16-bit fractional
  phase accumulator. No floating point and no lookup tables.
- **Saturating helpers:** `bh_pcm_saturate_s16()`, `bh_pcm_saturate_s32()` and
  `bh_pcm_add_saturating_s16()`.

No floating-point instructions, SIMD intrinsics or external multimedia
libraries are required. Architecture-specific acceleration can be added later
inside these functions without changing the public interface.

## 5. Backend abstraction

`bh_audio_sink_ops_t` defines six operations: `configure`, `write`,
`capacity`, `start`, `stop` and `reset`. The playback engine talks only to this
vtable. Future drivers can implement it for VirtIO Sound, Intel HDA, USB Audio,
ARM I2S, external audio DSPs or hardware codecs without changing the
processing or playback code.

The deterministic simulated backend (`bh_audio_sink_sim_t`) uses caller-owned
ring storage. It supports:

- Configurable FIFO capacity.
- Configurable per-write frame limit to model partial backend writes.
- Capacity query and FIFO drain (`bh_audio_sink_sim_read`).
- Deterministic write-error injection for recovery tests.
- Counters for accepted frames, drained frames and start/stop/reset calls.

## 6. Playback engine

The playback engine uses a caller-owned S16 frame ring buffer and performs no
dynamic allocation.

States: `STOPPED` (also the initialized state), `PLAYING`, `PAUSED`,
`DRAINING`, `END_OF_STREAM` and `ERROR`.

Operations:

- `bh_audio_playback_init()` validates the configuration, configures and resets
  the sink.
- `bh_audio_playback_play()` starts from `STOPPED` or resumes from `PAUSED`.
- `bh_audio_playback_resume()` is the explicit `PAUSED -> PLAYING` transition.
- `bh_audio_playback_pause()` stops the sink and retains queued frames.
- `bh_audio_playback_stop()` returns to `STOPPED` from any state, clears the
  ring and clears a latched backend error. `bh_audio_playback_cancel()` is the
  cancellation entry point and has the same clearing behavior.
- `bh_audio_playback_drain()` marks end of input. `PLAYING` enters `DRAINING`;
  when the ring is empty the sink is stopped and the state becomes
  `END_OF_STREAM`.
- `bh_audio_playback_write()` accepts partial writes into free ring space and
  returns `BH_AUDIO_ERR_AGAIN` when the ring is full.
- `bh_audio_playback_pump()` pushes contiguous ring frames to the sink within
  the sink's capacity. Partial writes commit exactly the accepted frame count,
  so frames are neither duplicated nor lost. Zero capacity or zero accepted
  frames is reported as backpressure (`BH_AUDIO_OK`, zero frames sent).
  Empty ring before drain returns `BH_AUDIO_ERR_UNDERRUN` and increments the
  underrun counter; queuing new frames and pumping resumes playback. A backend
  write error latches `ERROR`; recovery uses stop/cancel and play.

Playback position is a 64-bit presented-frame counter. Timestamps are derived
from the frame counter and configured sample rate in integer nanoseconds, with
no accumulated rounding error.

## 7. Resource constraints

- No dynamic allocation anywhere in the library.
- All buffers are caller-owned and fixed at initialization.
- `size_t` ring capacity and frame indexing wrap safely; capacities are
  configurable.
- `BH_PCM_MIX_MAX_STREAMS` and `bh_pcm_mix_config_t.max_streams` bound mixing.
- Optional features compile out with `BH_AUDIO_ENABLE_MIX=0` and
  `BH_AUDIO_ENABLE_RESAMPLE=0` (CMake options `BHARAT_AUDIO_ENABLE_MIX` and
  `BHARAT_AUDIO_ENABLE_RESAMPLE`).
- `-Os` object code sizes on x86_64 GCC 13.3: `bh_pcm.o` 2415 bytes text,
  `bh_wav.o` 1948 bytes, `bh_audio_sink.o` 1583 bytes + 48 bytes data,
  `bh_audio_playback.o` 1746 bytes.
- Structure sizes on x86_64: `bh_wav_decoder_t` 112 bytes,
  `bh_audio_playback_t` 120 bytes, `bh_audio_sink_sim_t` 112 bytes (compiler
  layout may vary on 32-bit targets).
- No floating-point operations and no large lookup tables.

## 8. Host verification

All results below were observed on the x86_64 host with GCC 13.3.0. No
cross-compilers, QEMU or audio hardware were used.

| Check | Command | Status |
|---|---|---|
| PCM unit tests | `test_audio_pcm` | PASS |
| WAV unit tests | `test_audio_wav` | PASS |
| Playback unit tests | `test_audio_playback` | PASS |
| Stress (100,000 malformed WAV + 10,000 playback lifecycle iterations) | `test_audio_stress` | PASS |
| ASan + UBSan (`-fsanitize=address,undefined -fno-sanitize-recover=all`) for all four suites | gcc sanitizer builds | PASS |
| Feature exclusion (`BH_AUDIO_ENABLE_MIX=0`, `BH_AUDIO_ENABLE_RESAMPLE=0`) | compiled + `test_audio_pcm` | PASS |
| Native audio output | - | NOT_RUN (simulated backend only) |
| arm64 / riscv64 / arm32 / riscv32 builds | - | NOT_RUN (no cross-compilers or QEMU in this environment) |
| MMU-Lite / MPU boot validation | - | NOT_RUN (no target build or emulator) |

Host benchmark (`bench_audio`, GCC 13.3.0, `-O2`, x86_64):

| Workload | Observed throughput |
|---|---|
| Fixed-point volume, 20 x 48 kHz stereo | 1169.7 MiB/s |
| U8 to S16 conversion, 20 x 48 kHz stereo | 1430.1 MiB/s |
| Mix of 4 stereo streams, 10 x 48 kHz | 220.9 MiB/s output |
| WAV decode, 20 x 192044-byte files | 317.3 MiB/s input |

The stress run completed in about 0.06 s without sanitizers, including 100,000
malformed-input iterations and 10,000 lifecycle iterations with 4,955 frames
compared against an independent expected sequence.

## 9. Host test coverage

- **PCM:** format validation, frame sizing, U8/S16 conversion with independently
  computed silence, impulse and ramp values, unaligned buffers, mono/stereo
  conversion, Q16 volume, saturation, mute, mixing with clipping, muted and
  short sources, stream-limit and channel-mismatch rejection, linear
  resampling up/down and channel handling.
- **WAV:** valid 8-bit mono (16 kHz), 16-bit stereo (44.1 kHz) and 16-bit mono
  (48 kHz) files decoded with one-byte input steps and one-frame output
  capacity; unknown odd-sized chunks with padding; extended `fmt ` chunk;
  odd-sized data chunk; zero-length data; malformed headers, sizes, alignment
  and duplicate chunks; unsupported encodings, depths, channels and rates;
  missing padding; truncation at every byte offset.
- **Playback:** invalid initialization, sink wrapper validation, all state
  transitions, repeated play/pause/stop, ring wraparound, partial backend
  writes, partial queue writes, backpressure, underrun and recovery, error
  injection and recovery, cancellation, capacity-one ring, frame counters and
  nanosecond timestamps.
- **Stress:** deterministic random and mutated WAV inputs with canary-guarded
  output buffers, plus randomized playback lifecycles with independent
  frame-sequence verification.

## 10. Integration guidance and remaining work

To integrate a hardware backend:

1. Implement `bh_audio_sink_ops_t` in the driver or service layer.
2. Map `capacity` to the device's free transfer ring space in frames.
3. Return `BH_AUDIO_OK` with a partial `frames_written` when only part of the
   transfer fits; return an error only on real device failure.
4. Derive `start`/`stop` from stream enable/disable, and `reset` from transfer
   queue and error-state cleanup.
5. Drive `bh_audio_playback_pump()` from a timer, interrupt bottom half or
   worker thread according to the platform's policy.

Remaining work, intentionally outside this PR:

- Native audio drivers: VirtIO Sound, Intel HDA, USB Audio, ARM I2S and
  hardware codec integrations.
- A userland audio service, capability-mediated device access and stream
  routing.
- Integration with the existing BHM1 media player events and audio/video clock
  synchronization.
- 24-bit and 32-bit PCM decoding/conversion.
- Architecture-specific SIMD/accelerated processing kernels.
- Cross-architecture and QEMU/board validation once toolchains are available.

This implementation does not close the parent multimedia epic.
