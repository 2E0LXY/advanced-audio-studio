# Advanced Audio Studio — UI/UX design baseline

This document governs the **future** React + Tailwind CSS v4 + shadcn/ui desktop experience. The current Win32 sliders are a temporary audio-DSP diagnostic editor and do not meet the final product design.

## Information architecture

- **Mixer / devices**: input and output endpoints, visible connection/processing status, explicit monitor path, sample rate and channel information.
- **Equaliser**: interactive frequency graph, graphic 31-band and fully parametric controls, A/B, reset, safe preamp/headroom indicator.
- **Effects rack**: ordered effect processors with per-effect power toggles, draggable order where supported, bypass, latency and clip indicators.
- **Presets**: active device/profile selector, save/save as, import/export, unsaved-changes indicator.
- **Settings**: theme, start with Windows, update policy, audio backend diagnostics; virtual device setup only once supported.

## Layout and look

Professional dark/light audio workstation rather than a decorative marketing dashboard. Neutral panels, restrained cyan highlight for *active* EQ selection, waveform/level indicators with textual status. Consistent semantic tokens for foreground, muted text, borders, focus and clipping warning. No emoji icons; Lucide icons have visible or accessible labels. Use device name prominently. Resizable window, minimum usable size 1024×680, keyboard navigation and logical tab order; at smaller sizes the band graph scrolls within a panel rather than shrinking sliders into impossible targets.

## Interaction and accessibility

- Every active control must change the audio engine; otherwise it is visibly disabled and accompanied by a 'not available' explanation.
- Select input/output devices explicitly. No automatic monitoring of a microphone to loudspeakers; audio feedback must be prevented by default.
- Never hide error state behind colour alone. Indicate clipped, bypassed, disconnected and missing-device states by text and icons.
- DSP changes update immediately without blocking the audio callback; use parameter smoothing to avoid clicks. Persist only after explicit preset save or transparent autosave.
- Include full keyboard controls: arrows for a selected band, Shift+arrows for fine adjustment, Space for bypass, Ctrl+S to save.
- Give each band an accessible name, e.g. '1 kHz, +3 dB'. Have numerical entry independent of mouse dragging.
- Help text explains that boosts require preamp reduction; show live peak/headroom estimates when available.
- Show VST3 or virtual-device UI only when the feature is actually implemented; never display a working-looking switch that silently does nothing.
- Respect OS reduced-motion settings; focus visibility, 4.5:1 normal-text contrast and 3:1 boundary/icon contrast.

## Target stack

- React + TypeScript, Tailwind CSS v4, shadcn/ui, Lucide, Recharts for non-time-critical statistics; Canvas/WebGL only for high-frequency spectrum rendering.
- Tauri or another suitably secure native shell after audio callback/thread isolation and build requirements are proven.
- C++ DSP behind a strict versioned native interface, without ever invoking JavaScript from the real-time audio callback.

## Acceptance gates

1. User sees clearly which physical device is selected and whether processing is active.
2. Bypass makes a measurable signal-path difference and is clearly indicated.
3. The 31-band controls have numerical values, correct logarithmic frequency labels, and match actual processing.
4. Errors include actionable recovery guidance; unplugging a device does not crash or silently revert to the wrong device.
5. Mouse, keyboard, screen reader, high-DPI, dark/light themes and Windows resize interactions are manually tested.
6. Changes are validated through ShipProof CI, then a real Windows audio-device smoke test; visual screenshots alone are not proof of DSP operation.

## Status

This is a **design specification**. No React/shadcn interface has been committed yet; real-time audio integration and actual UI usability remain unverified.
