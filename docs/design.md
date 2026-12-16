# Spectrae design

Spectrae is a real-time, audio-reactive music visualizer targeting Linux, Windows, Android phones, and Fire TV. It reacts to music played on the device (such as Spotify) at 60 FPS, keeps compatibility with MilkDrop `.milk` presets, runs at zero external cost, and is structured so AI coding agents can build and verify almost every change autonomously.

## Goals and constraints

- **Performance:** sustain 60 FPS on desktop, mid-range Android phones, and low-end Fire TV sticks by rendering directly to a native OpenGL or OpenGL ES surface with adaptive internal resolution.
- **MilkDrop compatibility:** ship a curated, pre-validated pack of community `.milk` presets without coupling the codebase to legacy MilkDrop internals.
- **Zero external cost:** rely on free, open-source libraries, local tooling, and free GitHub Actions runners on a public repository.
- **Autonomous AI workflow:** every build, unit test, layout check, and audio-reactivity check runs headlessly through `./x` with compact output and machine-readable JSON reports. Human interaction stays focused on product ideas, UI/UX review of generated gallery reports, and rare hardware escalations.
- **Store-compliant defaults:** ship dynamic LGPL-2.1 libraries and standard Android `MediaProjection` consent flows so the app works both for personal sideloading and future Play Store or Amazon Appstore releases.

## Platform scope and priority

Platforms are delivered in this order:

1. **Linux desktop:** primary development and headless verification host (OpenGL 3.3 Core, PipeWire and PulseAudio monitor capture, Mesa `llvmpipe` offscreen EGL for CI).
2. **Windows desktop:** native MSVC builds via GitHub Actions `windows-latest` and native host checks (OpenGL 3.3 Core, WASAPI loopback capture via `miniaudio`).
3. **Android phones:** OpenGL ES 3.0 via `SDLActivity`, minimal Kotlin shim (`AudioCapture.kt`) feeding a lock-free SPSC ring buffer through JNI.
4. **Fire TV (Fire OS):** Android APK with D-pad navigation, 5% overscan safe area, and adaptive internal resolution for weak GPUs (such as Mali-G31 and PowerVR GE8300). Vega OS sticks do not run Android APKs and are out of scope for native capture.
5. **Samsung TV (optional future phase):** Samsung TVs run Tizen OS, which sandboxes applications and prevents capturing audio from another app such as Spotify. Because Spotify runs inside the TV without microphone input, native Tizen audio capture is not viable. Living-room playback on a Samsung TV uses a connected Fire TV, or a future LAN WebGL receiver fed audio features from a phone or PC.

## Module architecture

Spectrae uses C++20 (`namespace spectrae`) in a strict ports-and-adapters layout. Each directory is its own CMake target, with PIMPL at adapter boundaries to keep incremental builds under 30 seconds and reduce merge conflicts across worktrees.

| Module | Responsibility | Allowed internal dependencies |
|---|---|---|
| `core/` | Pure domain types: `AudioFeatures`, `Clock`, `Rng`, `PresetCatalog`, `Scheduler`, `RingBuffer` | None |
| `ports/` | Pure abstract interfaces: `IAudioSource`, `IVisualizerEngine`, `IPresetRepository`, `IFrameSink`, `IClock`, `IRng` | `core/` |
| `app/` | Application orchestration and use cases: `Session`, `Director`, adaptive resolution governor | `core/`, `ports/` |
| `adapters/` | Concrete backends: `engine_projectm/`, `engine_native/`, `audio_pulse/`, `audio_wasapi/`, `audio_android/`, `render_gl/` | `core/`, `ports/` (and no cross-adapter includes) |
| `ui/` | Pure UI state, actions, themed overlay layout and renderer interface, D-pad focus model, and headless gallery scenes | `core/`, `ports/`, `app/` |
| `hosts/` | Composition roots (`desktop/`, `android/`): window lifecycle, SDL3 loop, JNI wiring, concrete adapter assembly | Any module |
| `tools/` | Offline CLI tools (`gallery/`, `react/`, `triage/`, `golden/`) | `core/`, `ports/`, `app/`, `adapters/`, `ui/` |
| `tests/` | Unit tests (`unit/`), shared adapter contract suites (`contract/`), and headless visual tests (`golden/`) | Target under test plus test doubles |

`./x lint-deps` verifies these dependency rules on every PR and blocks disallowed `#include` directives and CMake `target_link_libraries` edges.

## Graphics and engine boundary

See [ADR-0001](adr/0001-cpp20-sdl3-native-host.md) and [ADR-0002](adr/0002-projectm-isolation-and-milkdrop-strategy.md).

- `SDL3` owns the native window and GL/GLES context directly. There is no UI-framework texture bridge and no per-frame OpenGL state save/restore wrapper (which caused the stalls in the `legacy` Flutter prototype).
- `ProjectMEngine` lives strictly inside `adapters/engine_projectm/`, links `libprojectM` v4.1.8 from a pinned git submodule (`third_party/projectm`) as a dynamic LGPL-2.1 library, and exposes only `IVisualizerEngine`. CMake applies `third_party/patches/projectm-v4.1.8-deterministic-fbo.patch` to a copy in the build tree (and reconfigures when the patch changes), which adds FBO targets, injected frame time, and `srand()`-seeded randomness (see ADR-0002). Debug builds still compile libprojectM (not Spectrae code) with `-O2`, except under sanitizers and MSVC. `SPECTRAE_ENABLE_PROJECTM` turns it on when headless EGL is available and the submodule is checked out with `vendor/projectm-eval`. `ProjectMEngine` renders negative or non-finite frame times as 0 (libprojectM would read its wall clock for a negative time) and clamps the FPS derived from `delta_seconds` to `[1, 1000]`:
  - `submitAudio(AudioSpan)`
  - `renderFrame(FrameTime, TargetFbo)`
  - `loadPreset(PresetRef, Transition)`
  - `capabilities()`
- An early minimal `adapters/engine_native/` (a clean GLSL spectrum visualizer) implements the same `IVisualizerEngine` contract so the interface stays engine-agnostic.
- `adapters/render_gl/` provides a surfaceless EGL + OpenGL ES 3.0 context and an offscreen RGBA8 FBO with top-down readback and a dependency-free PNG writer, so tests and tools render on Mesa `llvmpipe` without a display server. CMake enables it (`SPECTRAE_ENABLE_HEADLESS_EGL`) when EGL and GLESv2 are found; Windows builds only the portable image and PNG code.
- **Adaptive resolution governor:** the engine renders into an internal FBO whose scale (for example 540p to 1080p) and per-vertex mesh size adjust from rolling p95 GPU frame time, then blits to the native swapchain.
- **Offline preset triage (`./x triage [--limit N] [--seed S] [--out PATH]`):** `spectrae_triage` (built with `SPECTRAE_ENABLE_PROJECTM`) renders each `.milk` file of `assets/presets.zip` (extracted with Python `zipfile` into `out/triage/cache/`, textures from `assets/textures.zip`) through `ProjectMEngine` on `llvmpipe`, in a fresh engine and FBO per preset: 30 fixed 60 FPS frames at 160x90 with a 120 BPM click track (`FixedClock`, `MemoryAudioSource`). `--limit N --seed S` sorts the archive and picks N presets with a `SplitMix64` partial Fisher-Yates shuffle; no flags runs the whole archive. Both `./x` and `spectrae_triage` reject negative or non-numeric counts. Tiering uses only deterministic inputs, so two runs with the same presets and flags write a byte-identical `manifest.json` whatever the host load:
  1. `blocked`: a correctness or quality failure. Load failure, a render exception, a non-finite metric, every frame all-black, mean luminance above `0.98` (`--max-luminance`), every frame a single color, or zero motion between frames. The manifest records the reason. Render time never blocks a preset.
  2. `tv-safe`: static complexity score at most `--tv-max-complexity` (default `100`).
  3. `desktop-only`: everything else.

  The complexity score is computed from the `.milk` text alone (`preset_complexity()` in `tools/triage/`): `10 + lines` for each custom warp or composite shader, `20` per blur level the shaders sample (`GetBlur1..3`, `sampler_blur1..3`), `2` per `per_pixel_N` equation, `8` per enabled custom wave plus `1` per per-point equation, and `2` per enabled custom shape instance (`num_inst`, clamped to `[1, 1024]`). Over the 9,795 presets in `assets/presets.zip` the default cap of `100` scores 25% of them as TV candidates (before quality blocks), a deliberately conservative start for Fire TV. The score ranks presets by GPU work; it does not predict device frame times, which M4/M5 measure on Fire TV with `./x hw`.

  `manifest.json` (schema version 1, read by `PresetManifestRepository`) holds `version`, `generated_by`, `counts` (`tv_safe`, `desktop_only`, `blocked`), and `presets` sorted by path, each with `id` (relative path without extension), `name`, `path` (relative to `--presets-dir`, forward slashes), `tier`, `complexity_score`, `mean_luminance`, `avg_motion`, and `reason` (empty unless blocked). Host timings are advisory and go to a separate file (`--timings-out`, `out/triage/timings.json` from `./x triage`): per preset `load_ms` (includes creating the projectM instance) and the median render-thread CPU `render_ms` over frames 1-29 (frame 0 pays for lazy shader compilation). `./x triage` deletes both files before each run, so a failed run never leaves stale output. `LP_NUM_THREADS` defaults to `0` (a caller's value wins), which renders these small targets faster with identical pixels. The app ships only the curated manifest and allowlisted presets.

## UI presentation

The visualization owns the whole screen. `UiState` defaults to `fullscreen = true` and `overlay_visible = false`, so no HUD or button is drawn until the user interacts.

`ui::OverlayAutoHide` decides when the overlay is on screen. `on_user_activity()` shows it, `tick(dt_seconds, preset_drawer_open)` hides it after 3 seconds of inactivity (configurable), and `toggle()` or `hide_now()` hide it at once. An open preset drawer keeps a visible overlay on screen. Time only comes from `tick`, never from the wall clock. The host copies `is_visible()` into `UiState::overlay_visible` each frame.

Hosts reach the overlay through three types, so its look can change without touching `core/`, `ports/`, `app/`, or `adapters/`:

- `UiState`: what to show.
- `UiAction`: what the user asked for. The host maps its input events to these.
- `IUiOverlayRenderer`: draws the overlay for a `UiState` onto the target the implementation was built with. `SoftwareOverlayRenderer` rasterizes into an RGBA image; a GL or Dear ImGui renderer implements the same interface.

The built-in layout takes its colors, corner radii, and stroke widths from `UiTheme` (`default_dark_theme()`). A new theme restyles it without layout changes; a different skin implements `IUiOverlayRenderer`.

## Desktop host

`hosts/desktop/` builds `spectrae_desktop` on Linux and Windows against SDL3 `3.2.30`, fetched with `FetchContent` into `SPECTRAE_DEPS_CACHE/sdl3-3.2.30-src` and linked statically with the audio, GPU, camera, haptic, sensor, and dialog subsystems off. Without X11 or Wayland headers, CMake builds SDL3 as a console build (no windowing), which is all `--selftest` needs.

- **Split:** `spectrae_desktop_lib` holds the pure logic (`DesktopCliOptions` parsing, `DesktopController`, `OverlayLayer`, the selftest report) with no SDL or GL, so its unit tests run on every platform. The executable adds the SDL3 window loop, engine and audio assembly, `GlCompositor`, and `--selftest`.
- **Controller:** `DesktopController` maps keys (an SDL-free `Key` enum) and pointer clicks to `UiAction`s, applies them to the bound `app::Director`, drives `OverlayAutoHide`, and projects the director into `UiState` (preset name and tier, favorite, lock, a drawer of up to 8 playable presets from the current one, audio label, FPS, and internal scale). Its `revision()` changes only when the overlay's pixels would, so hosts re-rasterize only then.
- **Input:** `F`/`F11` toggle fullscreen; `H` toggles the overlay; `Space`, `Tab`, or a click reveal it; `Right`/`N` and `Left`/`P` change preset, `L` locks, `V` favorites, `B` bans, `D` opens the preset list, `E` switches between `ProjectMEngine` and `NativeShaderEngine` when both are built (the host rebuilds the `Session`). `Esc` closes the preset list, then hides the overlay, and quits only when the overlay is already hidden; `Q` quits. Preset keys never reveal a hidden overlay. With the overlay up, a click on a button triggers it, a click on a panel keeps the overlay up, and a click on the visualization hides it; pointer motion keeps a visible overlay up but never reveals it. The cursor is hidden in fullscreen while the overlay is hidden. Selecting a drawer row jumps directly to that preset through `Director::select_preset()`.
- **Rendering:** on GLES 3.0 builds (`SPECTRAE_ENABLE_HEADLESS_EGL`), SDL3 creates a GLES 3.0 context (through EGL on Linux). Each frame `Session::tick` renders into an internal FBO at the governor's scale, `Director::internal_dimensions()` gives the rendered sub-rectangle, and `GlCompositor` upscales it to the swapchain with `glBlitFramebuffer`. Only while `overlay_visible` is true, `SoftwareOverlayRenderer` rasterizes into a transparent RGBA layer that is uploaded to a texture and alpha-blended on top; a hidden overlay costs nothing. The frame time fed to the governor covers rendering and compositing up to `glFinish`, not the vsync wait. Builds without GL engines (Windows until M3, or `--engine none`) present the overlay over a frozen test pattern through `SDL_Renderer`.
- **Assembly:** `--engine auto` picks projectM, then the native engine, then none. projectM plays `--manifest` presets through `PresetManifestRepository` (paths resolved against `--presets-dir`, default the manifest's directory; favorites and bans in `--prefs`, default `preferences.json` beside the manifest), or the `fixtures/presets/*.milk` files without a manifest. The native engine plays its two built-in presets. Audio defaults to live capture (`--audio live`, alias `pulse`): `PulseAudioSource` on Linux, `WasapiAudioSource` loopback on Windows. When capture fails it falls back to a synthetic 120 BPM click track over a 55 Hz bass line and shows an overlay banner. The alternatives are `--audio synthetic` or `--audio PATH.wav` through `WavFileSource`, looped.
- **Selftest:** `spectrae_desktop --selftest [--frames N] [--width W] [--height H] [--engine ...] [--audio ...] [--out PATH]` (defaults 120 frames, 640x360, synthetic audio, `out/desktop_selftest.json`) needs no display server. With GL it renders through `HeadlessEglContext` and an `OffscreenFramebuffer` standing in for the swapchain, using the same `GlCompositor` path; without GL it runs the software path. A fixed 60 FPS clock and scripted keys show the overlay at N/3 (`H`, `Right`), open the drawer at N/2 (`D`, `V`), close it and hide the overlay at 2N/3 (`Esc`, `Esc`, `L`), and switch engines at 5N/6 when both are built. The JSON report holds `status`, `engine`, `renderer`, `audio_source`, `frames_rendered`, `presets_loaded`, `p50_ms`/`p95_ms`/`p99_ms`, `final_scale`, `overlay_hidden_frames`, `overlay_visible_frames`, `overlay_drawn_frames`, `non_black_frames`, `engine_switches`, and `failures`. It fails, exiting 1, on any all-black frame, a non-finite or negative timing, a scale outside (0, 1], fewer frames than requested, no preset loaded, an overlay that was not both hidden and shown (from 6 frames), an overlay drawn while hidden, a start with the overlay up, or an `Esc` that does not quit once the overlay is hidden. CTest runs it for 30 frames (`desktop_selftest`). In the window, `--frames N` quits after N frames for smoke tests on a real display.

## Audio capture and fallback policy

See [ADR-0003](adr/0003-audio-capture-and-platform-fallbacks.md).

- **Linux:** PipeWire or PulseAudio `.monitor` sink capture (`libpulse-simple` or native PipeWire stream).
- **Windows:** WASAPI loopback capture via `miniaudio`.
- **Android phones and Fire TV:**
  1. **Default, zero-friction:** `android.media.audiofx.Visualizer` on audio session 0 (8-bit post-mix waveform and FFT at roughly 20 Hz). Needs only a one-time `RECORD_AUDIO` + `MODIFY_AUDIO_SETTINGS` grant and no per-session consent dialog; works on API 28 Fire OS 7 and when an app opts out of playback capture.
  2. **Optional high-fidelity:** `AudioPlaybackCapture` (Android 10 / API 29 and newer, with store-compliant `MediaProjection` consent and `foregroundServiceType=mediaProjection`) for media apps that permit playback capture. On sustained silence while music is active, it falls back to `Visualizer(0)` automatically.
  3. **Last resort:** microphone capture on phones only when explicitly selected or the digital paths fail, disabled by default on TV.

  M0 on a Samsung SM-F966B (Android 17, API 37) with Spotify 9.2.8.2987: `Visualizer(0)` received full-range signal at 19.4 Hz, while `AudioPlaybackCapture` read only zeros because Spotify keeps its stream off the remote submix at runtime despite declaring `ALLOW_AUDIO_PLAYBACK_CAPTURE`. Fire TV verification moves to M5. Details are in ADR-0003.

All audio capture adapters push interleaved float PCM into a lock-free single-producer single-consumer (SPSC) ring buffer owned by `core/`. The render thread never blocks the audio thread.

`adapters/audio_android/` is the portable C++ half of the Android chain: it converts float32, PCM16, and 8-bit `Visualizer` waveform blocks, tracks the active fallback mode and its UI banner, and builds its JNI exports only for Android. Desktop tests cover everything except the JNI bridge.

## Verification and AI autonomy

See [ADR-0004](adr/0004-autonomous-ai-verification-and-tooling.md).

- **Deterministic core:** `core/`, `app/`, and engine adapters never read system wall-clock time or global audio devices. Fixed `FrameTime`, seeded `IRng`, and injected `WavFileSource` fixtures make rendering reproducible.
- **Single CLI `./x`:** exposes `doctor`, `lint-deps`, `build`, `test`, `gallery`, `react`, `triage`, `check`, `android`, `hw`, and `dev`. Every command prints at most 10 summary lines and writes structured JSON to `out/`.
- **Shared dependency cache and throttled builds:** CMake `FetchContent` pins Catch2, SDL3, Dear ImGui, and miniaudio (on Windows) in `SPECTRAE_DEPS_CACHE`, which defaults to `~/.cache/spectrae-deps` on POSIX and `%LOCALAPPDATA%/spectrae-deps` on Windows. Only version-keyed source directories live in the shared cache, while subbuild and build directories stay inside each build tree. `libprojectM` stays a pinned git submodule. On Linux, `./x build` caps parallel compile jobs to `min(3, max(2, cpu_count // 2))`, runs under `nice -n 15` and `ionice -c 3`, and serializes builds across worktrees with `flock` on `~/.cache/spectrae-build.lock`.
- **Headless UI gallery (`./x gallery`):** renders every registered UI scene across Desktop (1280x720), Mobile portrait (1080x2400), and TV (1920x1080 with scripted D-pad focus) using the pure C++ software rasterizer over a frozen test pattern behind the overlay (cross-platform on Linux and Windows). The `fullscreen_pure` scene covers the default with the overlay hidden: no widgets and no draw commands. Emits PNGs, a contact sheet, `manifest.json`, and automated lints (text overflow, 5% TV overscan safe area, focus reachability, touch target size at least 48dp, contrast ratio at least 4.5:1).
- **Headless reactivity gate (`./x react`):** generates deterministic 48 kHz stereo PCM16 WAV fixtures (`silence`, `click_120bpm`, `bass_drop`, `pink_noise`, `freq_sweep`) and reads them back through `WavFileSource` for 300 fixed 60 FPS frames per preset on Mesa `llvmpipe`. Verifies a motion-to-silence ratio of at least `5.0` across active fixtures against `max(avg_motion(silence), 1e-4)`, 120 BPM beat lag of at most `2` frames, zero all-black frames, zero non-finite metrics, and non-frozen output (`click_120bpm` average motion above `0.002` and peak motion above `0.02`). Covers the native presets and, when built with `SPECTRAE_ENABLE_PROJECTM`, the `fixtures/presets/spectrae_beat_flash.milk` fixture through `ProjectMEngine` (`spectrae_react --presets` treats `milk:<path>` and `*.milk` entries, any case, as MilkDrop presets). Defaults `LP_NUM_THREADS` to `0` (a caller's value wins), which renders these small targets faster with identical pixels. Emits `out/react.json` and a 10-frame filmstrip PNG per preset, and skips cleanly on Windows when headless EGL is disabled.
- **Batched hardware selftests (`./x hw`):** default PRs run zero physical hardware checks. PRs touching `hosts/android/`, `adapters/audio_android/`, JNI, or render backends get the `needs-hw` label and run `./x hw` over wireless `adb.exe` with `--selftest`, collecting p50, p95, and p99 frame times, dropped frames, audio underruns, and screenshots.

## Milestones

- **M0 (Validation spikes):** verify Spotify audio capture on a real phone (done 2026-12-16: `Visualizer(0)` passes, `AudioPlaybackCapture` is silent with Spotify; Fire TV capture checks move to M5), verify `libprojectM` v4.1.x FBO rendering, deterministic frame-time and RNG control, GLES 3.0 shader translation, and 60 FPS at 720p internal scale on Fire TV.
- **M1 (Core and autonomous loop):** set up `CMakePresets.json`, pinned cached `FetchContent` dependencies for Catch2, SDL3, and Dear ImGui, the `libprojectM` submodule, `core/`, `ports/`, `adapters/engine_native/`, `adapters/engine_projectm/`, offscreen EGL, `./x test`, `./x gallery`, and `./x react`.
- **M2 (Preset triage and Linux desktop):** implement `tools/triage/` over `assets/presets.zip`, generate tiered `manifest.json`, wire `adapters/audio_pulse/` and `hosts/desktop/`.
- **M3 (Windows desktop):** add `adapters/audio_wasapi/`, enable MSVC CI builds and tests on `windows-latest`, verify native Windows GPU performance.
- **M4 (Android phone):** add `hosts/android/`, `AudioCapture.kt`, JNI ring buffer bridge, default `Visualizer(0)` capture plus optional `AudioPlaybackCapture` with silence fallback, touch overlay UI, and `./x hw phone`.
- **M5 (Fire TV):** run the deferred Fire TV M0 capture checks (Fire OS and API level, native `MediaProjection` consent, `Visualizer(0)` signal with Spotify), add D-pad overlay navigation, 5% safe-area verification, adaptive resolution governor tuning, and `./x hw firetv`.
