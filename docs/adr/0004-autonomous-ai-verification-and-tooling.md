# ADR-0004: Autonomous AI verification pyramid and tooling

- **Status:** Accepted
- **Date:** 2026-12-15

## Context

Spectrae is built and maintained primarily by AI coding agents with minimal human intervention beyond product ideas and UI/UX feedback. Graphics and audio projects typically stall autonomous agents through verbose build logs, toolchain drift, non-deterministic rendering, uninspectable UI layouts, and physical hardware dependencies.

## Decision

1. **Single compact CLI (`./x`):** all local and CI commands run through `./x` (`doctor`, `lint-deps`, `commits`, `build`, `test`, `gallery`, `react`, `check`, `android`, `hw`, `dev`). Every command prints at most 10 summary lines to stdout and writes full logs and structured JSON to `out/`.
2. **Pinned toolchains and fast incremental builds:** pin CMake presets in `CMakePresets.json`, `FetchContent` dependencies for Catch2, SDL3, and Dear ImGui in `SPECTRAE_DEPS_CACHE`, the `libprojectM` submodule SHA, Gradle, NDK, and AGP versions, and the `clang-format` binary. Enable `ccache` or `sccache`, shared `FetchContent` source caching, and Gradle build caching so incremental builds stay under 30 seconds. `./x doctor` verifies every requirement and prints exact fix commands. Parallel worktrees share one `ccache` directory (C and C++ launchers), and the measured sweet spot is up to 3 concurrent implementation worktrees on disjoint modules plus 1–2 read-only review/merge agents, with builds serialized by `./x` through `flock`.
3. **Strict determinism in core and tests:** inject `IClock`, `IRng`, and `IAudioSource` everywhere. No wall-clock reads or live hardware audio inside tests.
4. **Four-layer test pyramid:**
   - **Unit and contract tests (`./x test`):** Catch2 tests for DSP/FFT (synthetic sine and impulse fixtures), SPSC ring buffer (under TSan/ASan/UBSan on Linux), preset catalog, scheduler, and shared contract suites run against every `IAudioSource` and `IVisualizerEngine` implementation.
   - **Headless UI gallery (`./x gallery`):** renders every registered UI scene across Desktop (1280x720), phones, a foldable, a tablet, and TV (1920x1080 with scripted D-pad sequences) using the pure C++ software rasterizer with a frozen test pattern behind the UI (cross-platform on Linux and Windows). Produces PNGs, a contact sheet, and `manifest.json` containing layout boxes, focus chains, and automated lints (text overflow, 5% TV overscan safe area, focus reachability, touch targets >= 48dp, contrast >= 4.5:1). A two-model `ui-council` reviews the contact sheet and sends only a concise HTML report for human UI/UX feedback.
   - **Headless audio-reactivity check (`./x react`):** renders 300 fixed-timestep frames across sample presets with deterministic fixtures (silence, 120 BPM click, bass-drop, pink noise, frequency sweep). Verifies motion-vs-silence ratio, beat lag <= 2 frames, and zero black, NaN, or frozen frames. Outputs a filmstrip PNG, motion-vs-beat plot, and a 5-second MP4 spot-check. Frame-time budgets are not measured on `llvmpipe`.
   - **Batched hardware selftests (`./x hw [phone|firetv|all]`):** 95%+ of PRs need no hardware and are gated only by Linux headless checks plus Windows MSVC CI. PRs touching `hosts/android/`, `adapters/audio_android/`, JNI, or render backends receive the `needs-hw` label and run `./x hw` over wireless `adb.exe` with `--selftest`, collecting p50, p95, and p99 GPU/CPU frame times, dropped frames, audio underruns, thermal state, and screenshots. The phone gates on fixed thresholds (see `docs/design.md`); stored device-tier baselines are not built yet.

## Consequences

- AI agents can implement, test, lint layouts, and prove audio reactivity end to end inside WSL and GitHub Actions without human intervention.
- Human attention stays reserved for product direction, UI/UX gallery review, initial device pairing, and rare `needs-hw` escalations.
- Building `./x doctor`, caching, offscreen EGL, `./x gallery`, and `./x react` comes before feature work so every later PR benefits from the automated safety net.
