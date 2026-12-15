# ADR-0003: Cross-platform audio capture and fallback policy

- **Status:** Accepted
- **Date:** 2026-12-15

## Context

Spectrae must react to music played by other apps on the same device (such as Spotify) without extra hardware or paid services. Each target OS imposes different audio-capture boundaries:

- **Linux:** PipeWire and PulseAudio expose `.monitor` sink sources without runtime permission prompts. SDL3's audio recording enumeration often omits monitor sources.
- **Windows:** WASAPI loopback reliably captures system output (and per-process capture on Windows 10 2004+).
- **Android phones:** `AudioPlaybackCapture` (API 29+) requires a `MediaProjection` consent dialog every session (single-use tokens on Android 14+) and a `foregroundServiceType=mediaProjection` foreground service. Apps may opt out of playback capture.
- **Older Fire TV devices:** Fire OS 7 is based on Android 9 (API 28) and has no `AudioPlaybackCapture`. Fire OS 8 (API 30) supports it, though some TV ROMs omit the `MediaProjection` prompt. Spotify plays natively inside the TV app, and TV usage does not assume a microphone.
- **Samsung TV (Tizen):** sandboxed Tizen apps cannot capture another app's audio or stay visible while another media app plays.

## Decision

1. **Uniform domain boundary:** all capture backends implement `ports/IAudioSource` and push interleaved float PCM into a lock-free SPSC `core::RingBuffer`. The render loop never blocks the audio thread.
2. **Linux (`adapters/audio_pulse/`):** capture the active sink's `.monitor` source via `libpulse-simple` (compatible with `pipewire-pulse`) or a native PipeWire stream. Do not rely on SDL3 recording for monitor sources.
3. **Windows (`adapters/audio_wasapi/`):** capture system output via WASAPI loopback (`miniaudio` `ma_device_type_loopback`).
4. **Android phones and Fire TV (`adapters/audio_android/` + `hosts/android/AudioCapture.kt`):** implement an ordered runtime fallback chain:
   - **Primary:** `AudioPlaybackCapture` on API 29+ with standard `MediaProjection` user consent and `foregroundServiceType=mediaProjection`.
   - **Secondary:** `android.media.audiofx.Visualizer` attached to audio session 0 (post-mix output, 8-bit waveform and FFT at roughly 20 Hz). Works on API 28 (Fire OS 7) and when a foreground media app opts out of `AudioPlaybackCapture`.
   - **Last resort:** microphone capture on Android phones only when explicitly selected or all digital paths fail. Disabled by default on TV.
5. **Store-compliant code paths:** never depend on `adb shell appops set <pkg> PROJECT_MEDIA allow` inside application logic. Keep optional ADB helpers strictly under `./x dev` for local personal testing.
6. **Samsung Tizen TV:** excluded as a local audio-capture target. Living-room playback on a Samsung TV uses a connected Fire TV, with an optional future LAN WebGL receiver receiving audio features from a phone or PC.

## Milestone 0 verification items

Before locking Android and TV capture code, M0 must verify on the user's actual phone and Fire TV:
- Whether Spotify allows `AudioPlaybackCapture` or produces silence.
- Whether `Visualizer(0)` receives active signal during Spotify playback on both devices.
- Whether `MediaProjection` consent works natively on the user's Fire TV OS version.

## Consequences

- Desktop capture is high-fidelity and frictionless.
- Older Fire OS 7 devices and capture-restricted apps still produce beat-reactive visuals via `Visualizer(0)` without requiring a microphone.
- Audio capture logic stays testable on desktop via `WavFileSource` and unit-tested ring buffers.
