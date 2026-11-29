# Advanced Audio Studio

Free open-source Windows audio processor — **development preview**.

**Current status:** Native C++ **offline DSP library**, tests and Windows 31-band editor. **The editor does not yet capture or modify system microphone or speaker audio.** This is a functional DSP foundation, **not a finished Equalizer APO/Peace replacement**.

## First milestone

- 31 logarithmically spaced peaking filters (-12 to +12 dB).
- Independent audio filter states for up to 8 interleaved channels.
- Sample rates 8–384 kHz; bands at/above Nyquist bypassed.
- Safe preamp range -30 to 0 dB; hard output clipping guard (**not a mastering limiter**).
- True passthrough when EQ is bypassed; basic Win32 slider UI.
- Windows CI build, DSP unit tests, and portable preview EXE artifact (**not an installer**).

## Build

Using Visual Studio 2022 Build Tools with C++ Desktop workload and CMake:

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

Preview executable: `build/Release/advanced-audio-studio.exe`. This installs **no** drivers, audio services, system effects or virtual audio devices.

## Roadmap

1. Safe user-mode WASAPI device capture/processing and measurable latency.
2. Reliable application routing / virtual microphone architecture; investigate driver signing.
3. Accessible desktop UX using React, Tailwind CSS v4, shadcn/ui and Lucide; profile management.
4. Parametric EQ, visual analyser, meters, VST3 host.
5. Noise suppression, compressor, limiter, gate, installation and uninstallation.

The finished product targets general-purpose Windows 10/11 audio. **No CAT or radio-specific functionality.**

## Engineering and safety

Real audio routing, device support, microphone compatibility, VST hosting and hardware acceptance are currently **UNVERIFIED**. Increasing multiple adjacent EQ bands can clip; a proper peak limiter and parameter smoothing will be required. Local tests do not prove Windows builds until the GitHub workflow succeeds. Equalizer APO and Peace are **not bundled**; upstream licensing must be reviewed before reuse.

## Licence

Original Advanced Audio Studio source code is MIT-licensed (see [LICENSE](LICENSE)). Reusing third-party software, notably Equalizer APO, Peace or VST SDK components, still requires a separate compatibility/licence audit.
