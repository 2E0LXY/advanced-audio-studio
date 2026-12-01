# DSP audit (independent review, Claude, 2026-11-30)

Scope: `main` (Qt6 header-only core, WASAPI engine), PR #1 `chatgpt/dsp-mvp` (Win32 31-band `dsp.cpp`), PR #2 `chatgpt/wasapi-discovery`.
Evidence labels: **[run]** reproduced by running code, **[read]** source reading only, **[CI]** needs the Windows CI/hardware to verify.
Nothing here has been tested with a physical audio device.

## Confirmed defects and status

| # | Area | Defect | Evidence | Where | Status |
|---|---|---|---|---|---|
| 1 | NaN/Inf | One non-finite input sample poisons recursive filter state; channel stays NaN/silent until restart | [run] main: 48000/48000 samples NaN next second; PR1: channel stuck at 0 | main `Biquad`, PR1 `Biquad` | main fixed (input sanitised, state self-heals); PR1 open |
| 2 | NaN/Inf | Out-of-range preset values (gain 1e30, NaN freq/Q/ratio) give NaN coefficients and NaN output to the driver | [run] 9 of 18 hostile cases produced non-finite audio | main `BiquadCoeffs::make`, `fromJson`, dynamics | fixed: `sanitised(Settings)` + coefficient validation |
| 3 | Clicks | Input/output gain and PR1 preamp change instantly (0.45 jump on a 0.5 peak) | [run] | main `Chain::apply`, PR1 `setPreamp` | main fixed (5 ms ramp); PR1 open |
| 4 | Clicks | Bypass is a hard switch with stale filter state (PR1 re-enable error 0.67 on a 0.2 tone) | [run] PR1; not reproduced on main (hard switch only) | main `Chain::process`, PR1 `processInterleaved` | main fixed (10 ms crossfade, state reset on re-entry); PR1 open |
| 5 | CPU | Denormals: silence after audio costs 6.7x CPU (main, 99 vs 15 ms per audio second) and 9.8x on PR1 (473 vs 48 ms; 31 bands stereo, 47% of a core) | [run] | both | main fixed (FTZ/DAZ guard per block); PR1 open |
| 6 | Multichannel | `channels > 2` clamped before computing the stride, corrupting interleaving | [run] | main `Chain::process` | fixed |
| 7 | Accuracy | PR1 uses constant Q = 1.41 for 1/3-octave bands: all sliders +6 dB measures +24 dB at 1 kHz | [run] | PR1 `setPeaking` default q | open (see recommendations) |
| 8 | Real-time | Capture thread allocates (`vector::resize`) per packet | [read] | main `wasapi_engine.cpp` | fixed (preallocated, chunked) |
| 9 | Latency | Capture and render clocks drift; ring buffer can grow to 0.68 s latency then overflow silently | [read]; needs hardware | main engine | mitigated: 60 ms high-water, drop to 30 ms, `underruns()` / `droppedSamples()` counters. Proper fix is adaptive resampling (open) |
| 10 | Thread safety | PR1 `Equalizer::setBand/configure` mutate coefficients while the audio thread reads; `enabled_` is a plain bool | [read] | PR1 | open |
| 11 | Thread safety | `Chain::setSampleRate` ran `apply()` on the caller thread; `current()` returned audio-thread data to the UI | [read] | main | fixed (published through the snapshot; TSan clean) |

## Verified OK
- Biquad stability: Jury criteria hold for every type, 8 kHz to 384 kHz, f 10 Hz to above Nyquist, Q 0.05 to 50, gain +/-24 dB [run, test R8].
- Measured gain equals analytic response at 8 kHz to 384 kHz [run].
- PCM16 round trip exhaustive over 65536 values (PR2) [read; ChatGPT reports CI pass].
- Main core, new tests: clean under ASan, UBSan and TSan locally [run, Linux g++ 13].

## Not verified (no evidence)
- WASAPI behaviour on hardware: format negotiation, mono/multichannel devices with `AUTOCONVERTPCM`, hot-unplug, measured latency [CI compile only].
- COM apartment: engine starts from the Qt UI thread (STA) while worker threads use MTA; works only if the interfaces are free-threaded [read].
- Windows 10 behaviour, installer, driver signing, VST3, per-application profiles: nothing implemented.

## PR #2 (`aas-devices`) notes
- Prints friendly names only; needs `IMMDevice::GetId` for stable selection and default-device roles.
- `std::wcout` stops printing on the first unrepresentable character; use `WriteConsoleW` or `_setmode(_O_U16TEXT)`.
- No `IsFormatSupported`/`GetMixFormat` extensible-subformat or channel-mask decoding yet. `main` already has `listDevices()` with IDs; reuse it.

## Recommendations
1. `main` and PR #1/#2 are two competing implementations (Qt6 10-band chain on `main`; Win32 31-band on PR #1). They conflict in `CMakeLists.txt`, `README.md`, `tests/test_dsp.cpp`, `.gitignore`. Pick one core (the audited `main` chain is the more complete) and port the 31-band bank into it.
2. 31-band graphic EQ: use Q about 4.32 (1/3 octave) and compensate band interaction, or the sliders will not match the response.
3. Add a graphic-EQ preamp/headroom indicator; the limiter is a safety net, not a substitute.

## 31-band graphic EQ (claude/graphic-eq-31)

- `src/core/graphic_eq.hpp`: 31 ISO 1/3-octave centres, peaking biquads at Q 4.318. `compensateGraphic()` solves for filter gains so the *combined* response hits the slider targets at the band centres (influence matrix inverse plus Newton refinement); `graphicPeakBoostDb()` gives the headroom indicator value.
- `Chain` runs the bank after the parametric bands; `update()`/`setSampleRate()` recompute compensation on the control thread, never on the audio thread. Bands above 0.45 x sample rate are dropped.
- Evidence (automated, Linux g++13, ASan/UBSan and TSan clean): all sliders +6 dB measure 6.00 dB at 1 kHz at 44.1/48/96 kHz (uncompensated: about +24 dB); mixed profile centre error 0.003 dB; alternating +/-12 dB error 0.02 dB with filter gains up to 20.2 dB (clamp is 24 dB).
- Not covered: response between centres (graph interpolation), phase, any device or WASAPI behaviour, Qt UI (sliders not yet wired; presets store `graphic31`/`graphicEnabled`).

## Real-time-safe Chain (claude/rt-safe-chain, task #22)

Addresses ChatGPT review #151 findings 1, 2, 3, 5, 6 (and corrects finding 4's comment).

| Finding | Before (PR #4) | Now |
|---|---|---|
| Incoherent publication | dirty flag set before graphic compensation/sample rate were updated | One immutable `Plan` per generation (sanitised settings, sample rate, compensation, all coefficients, dynamics configs), built under a control-side mutex and published through a lock-free triple buffer |
| Audio-thread blocking | first block took a blocking mutex; later blocks used try_lock | Audio thread takes no lock at all (two atomic exchanges per block; no claim of wait-freedom for the control side, which is mutex-serialised) |
| RT coefficient maths | `apply()` ran trig/pow/exp on the audio thread | Audio thread only copies prepared values and starts coefficient glides (plain arithmetic) |
| Filter clicks | coefficients hard-swapped | 20 ms per-sample linear coefficient glide (the (a1,a2) stability triangle is convex, so intermediate sets are stable); an unchanged target never restarts a glide; switching a band off glides its numerator to its denominator (transparent pole/zero cancellation) and only skips it once its state has decayed, and switching on starts from that transparent form |
| Channel handling | silent: only 2 channels processed | `Chain::processedChannels()` advertises 2; further channels pass through sanitised (tested) |
| Sample-rate extremes | untested | 8 kHz to 768 kHz tested, unusable graphic bands dropped |

Evidence (automated, Linux g++13; ASan/UBSan and TSan clean, `-Werror`):
- `tests/test_rt_safety.cpp`: `process()` completes while the control mutex is held by another party; 0 heap allocations on the audio thread in 3000 blocks with a concurrent publisher; about 4800 generations adopted under concurrent `update()`/`setSampleRate()` with 0 inconsistent (rate, targets, compensation and graphic coefficients agree); finite output.
- `tests/test_transitions.cpp` (uses only the public API, so it also runs on the old Chain): largest post-change step relative to steady state. Old Chain: 79.9x (alternating graphic +/-12 dB flipped, 60 Hz tone), 4.6x (250 Hz), 1.8x (4 kHz), 1.75x (graphic +9 to -9). New Chain: worst 1.04x over 14 scenarios. A 5 ms glide still gave 1.51x at 60 Hz; 20 ms gives 1.04x.
- CPU: 23.0 to 26.6 ms per audio second (stereo, all 41 bands active, -O2, x86-64 Linux): +16 %, about 2.7 % of one core.

- `tests/test_rt_safety.cpp` (seeded, 150 trials, one change each; overshoot measured against the larger of the before/after peaks): old hard swap max 1.47x over 400 sweep trials; new glide 1.11x in the same sweep and 1.19x in the in-test sweep (bound asserted: 1.3x). Per-band gain changes were previously worse with a plain linear glide (1.90x vs 1.35x old); the transparent on/off form removed that. A mutation check (removing the unchanged-target early return) makes the repeated-update test fail.
- Coefficient-coherence test records the maximum difference; the CI TSan failure seen once on GitHub runners is not root-caused (1e-9 tolerance is a workaround, not an explanation).

Not covered: Windows execution of these tests (CI builds and runs them on Windows runners; no audio hardware), glide length versus perceived latency (20 ms is a parameter in `buildAndPublish`), dynamics-parameter changes (still applied instantly), headroom/true-peak protection (task #23), channel counts above 2.
