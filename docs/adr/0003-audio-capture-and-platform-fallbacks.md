# ADR-0003: Cross-platform audio capture and fallback policy

- **Status:** Accepted
- **Date:** 2026-12-15 (revised 2026-12-16 with Milestone 0 phone results)

## Context

Spectrae must react to music played by other apps on the same device (such as Spotify) without extra hardware or paid services. Each target OS imposes different audio-capture boundaries:

- **Linux:** PipeWire and PulseAudio expose `.monitor` sink sources without runtime permission prompts. SDL3's audio recording enumeration often omits monitor sources.
- **Windows:** WASAPI loopback reliably captures system output (and per-process capture on Windows 10 2004+).
- **Android phones:** `AudioPlaybackCapture` (API 29+) requires a `MediaProjection` consent dialog every session (single-use tokens on Android 14+) and a `foregroundServiceType=mediaProjection` foreground service. Apps may opt out of playback capture, either in the manifest or per stream at runtime. `android.media.audiofx.Visualizer` on session 0 needs only the `RECORD_AUDIO` and `MODIFY_AUDIO_SETTINGS` permissions and no per-session dialog.
- **Older Fire TV devices:** Fire OS 7 is based on Android 9 (API 28) and has no `AudioPlaybackCapture`. Fire OS 8 (API 30) supports it, though some TV ROMs omit the `MediaProjection` prompt. Spotify plays natively inside the TV app, and TV usage does not assume a microphone.
- **Samsung TV (Tizen):** sandboxed Tizen apps cannot capture another app's audio or stay visible while another media app plays.

## Decision

1. **Uniform domain boundary:** all capture backends implement `ports/IAudioSource` and push interleaved float PCM into a lock-free SPSC `core::RingBuffer`. The render loop never blocks the audio thread.
2. **Linux (`adapters/audio_pulse/`):** capture the active sink's `.monitor` source via `libpulse-simple` (compatible with `pipewire-pulse`) or a native PipeWire stream. Do not rely on SDL3 recording for monitor sources.
3. **Windows (`adapters/audio_wasapi/`):** capture system output via WASAPI loopback (`miniaudio` `ma_device_type_loopback`).
4. **Android phones and Fire TV (`adapters/audio_android/` + `hosts/android/AudioCapture.kt`):** capture with the following policy (revised after the [Milestone 0 phone results](#milestone-0-phone-verification-results)):
   - **Default, zero-friction path:** `android.media.audiofx.Visualizer` attached to audio session 0 (post-mix output, 8-bit waveform and FFT at roughly 20 Hz). It needs only a one-time `RECORD_AUDIO` + `MODIFY_AUDIO_SETTINGS` grant, shows no per-session screen-capture consent dialog, and received full-range signal from Spotify on the M0 phone. It also covers API 28 (Fire OS 7) and media apps that opt out of `AudioPlaybackCapture`.
   - **Optional high-fidelity path:** `AudioPlaybackCapture` on API 29+ with store-compliant `MediaProjection` user consent and `foregroundServiceType=mediaProjection`, for media apps that permit playback capture (full-rate PCM). The user opts in. If the capture stays silent for a sustained period while music is active, Spectrae falls back to `Visualizer(0)` automatically.
   - **Last resort:** microphone capture on Android phones only when explicitly selected or all digital paths fail. Disabled by default on TV.
5. **Store-compliant code paths:** never depend on `adb shell appops set <pkg> PROJECT_MEDIA allow` inside application logic. Keep optional ADB helpers strictly under `./x dev` for local personal testing.
6. **Samsung Tizen TV:** excluded as a local audio-capture target. Living-room playback on a Samsung TV uses a connected Fire TV, with an optional future LAN WebGL receiver receiving audio features from a phone or PC.

## Milestone 0 verification items

Before locking Android and TV capture code, M0 must verify on the user's actual phone and Fire TV:
- Whether Spotify allows `AudioPlaybackCapture` or produces silence. Phone: silence (see below). Fire TV: deferred to M5.
- Whether `Visualizer(0)` receives active signal during Spotify playback on both devices. Phone: yes (see below). Fire TV: deferred to M5.
- Whether `MediaProjection` consent works natively on the user's Fire TV OS version. Deferred to M5.

## Milestone 0 phone verification results

Measured on 2026-12-16 with a temporary probe APK (`io.github.bert0ns.spectrae.m0probe`, uninstalled afterwards) over `adb.exe`.

| Field | Value |
|---|---|
| Device | Samsung SM-F966B, Android 17 (API 37), `arm64-v8a`, OpenGL ES 3.2 Qualcomm Adreno 830 |
| Media app | Spotify `com.spotify.music` 9.2.8.2987, `targetSdk` 37, `privateFlags` include `ALLOW_AUDIO_PLAYBACK_CAPTURE` |
| Playback state | Active (`music_active=true`, `music_vol=3/15`) |
| `Visualizer(0)` | **Pass** (`SIGNAL_DETECTED`) |
| `AudioPlaybackCapture` | **Silence** (`status=SILENCE`) |
| Capture-to-visual latency | Not measured in M0; `./x hw phone` reports audio and frame timing in M4 |

**`android.media.audiofx.Visualizer(0)`: pass.** Over 5 s the probe received 97 waveform and 97 FFT callbacks (19.4 Hz, `capture_size=1024`). All 97 FFT frames were non-zero, the waveform used the full 8-bit range (`max_dev=127`), `rms=0.4499`, and `peak_fft=178.9`. Only the standard `RECORD_AUDIO` and `MODIFY_AUDIO_SETTINGS` permissions were needed, with no `MediaProjection` screen-share dialog.

**`AudioPlaybackCapture` (`MediaProjection` + `foregroundServiceType=mediaProjection`): silence.** The consent flow completed cleanly, and `AudioRecord` read 239,904 stereo 48 kHz PCM16 frames with `read_errors=0` and `projection_stopped=false`, but every sample was zero (`peak=0`, `rms=0.00000`, `active_pct=0.0`). `APM_AudioPolicyManager` kept Spotify's `deep_buffer` stream routed only to `AUDIO_DEVICE_OUT_SPEAKER`, never to `AUDIO_DEVICE_OUT_REMOTE_SUBMIX`. Spotify therefore opts out of playback capture at the stream level at runtime, even though its manifest sets `ALLOW_AUDIO_PLAYBACK_CAPTURE`. A manifest check alone cannot predict whether capture will work, which is why the optional path needs runtime silence detection.

**Fire TV:** physical Fire TV and TV devices will only be attached toward the end of the project. Fire TV M0 verification (Fire OS and API level, native `MediaProjection` consent, `Visualizer(0)` signal with Spotify) moves to Milestone 5 and does not block Milestone 4 Android phone delivery.

## Consequences

- Desktop capture is high-fidelity and frictionless.
- Older Fire OS 7 devices and capture-restricted apps still produce beat-reactive visuals via `Visualizer(0)` without requiring a microphone.
- On phones, Spotify works out of the box through `Visualizer(0)` with a one-time permission grant and no per-session dialog. The trade-off is 8-bit, roughly 20 Hz input, which is enough for beat and spectrum reactivity but not full-rate PCM.
- `AudioPlaybackCapture` is opt-in. Because apps can opt out per stream at runtime, it needs silence detection and an automatic return to `Visualizer(0)`.
- Audio capture logic stays testable on desktop via `WavFileSource` and unit-tested ring buffers.
