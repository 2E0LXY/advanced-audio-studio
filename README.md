# Advanced Audio Studio

Free open-source Windows audio equaliser and microphone processor.

| Item | Detail |
|---|---|
| Language | C++20, Qt6 Widgets |
| Audio | WASAPI shared mode, event-driven, float32 stereo 48 kHz (Windows resamples) |
| Chain | Input gain, high-pass, 10-band EQ, gate, compressor, limiter, output gain |
| Presets | JSON |
| Build | CMake; CI on GitHub Actions (Linux DSP tests, Windows app) |

## Routing

The app captures from one device and renders to another. To process a microphone for other applications, install a virtual audio cable, select the microphone as input and the cable's playback endpoint as output, then select the cable's recording endpoint in the target application. System-wide EQ on playback needs a virtual driver or APO and is not implemented.

## Build

```
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build
```

DSP core (`src/core`) is header-only and portable; tests build on any platform with `-DAAS_BUILD_APP=OFF`.

## Status

- DSP core: tested (filter response, gate, compressor, limiter, bypass, stability, FFT, response curve).
- UI: live spectrum with EQ response curve overlay.
- WASAPI engine and UI: CI-built; hardware behaviour not yet verified.
