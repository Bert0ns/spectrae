# ADR-0002: libprojectM v4 isolation and MilkDrop strategy

- **Status:** Accepted
- **Date:** 2026-12-15

## Context

Spectrae is inspired by MilkDrop and already carries an archive of 9,992 community `.milk` presets (`assets/presets.zip`) and textures (`assets/textures.zip`). Writing a MilkDrop-compatible engine from scratch (EEL2 evaluator, per-frame and per-vertex equations, custom waves and shapes, HLSL ps_2/ps_3 to GLSL translation, blur pyramid) takes person-years. Converting 10,000 presets with an AI model is unverifiable without a reference MilkDrop renderer. At the same time, coupling the application directly to legacy MilkDrop code or shipping unverified 1990s presets risks crashes, shader errors, and poor TV frame rates.

## Decision

1. **Strict adapter isolation:** wrap `libprojectM` v4.x inside `adapters/engine_projectm/` behind `ports/IVisualizerEngine` (`submitAudio`, `renderFrame(FrameTime, TargetFbo)`, `loadPreset(PresetRef, Transition)`, `capabilities`). No `projectM` header may be included outside `adapters/engine_projectm/`.
2. **Dynamic LGPL-2.1 linking:** pin `libprojectM` as a git submodule under `third_party/` and ship it as a shared library (`.so` / `.dll`) to comply with LGPL-2.1 at zero cost and remain store-compatible.
3. **Spectrae owns control flow:** do not use projectM's playlist library. `core/` owns the preset catalog, scheduler, deterministic clock, RNG seed, and adaptive resolution governor.
4. **Honest interface via `engine_native`:** implement a minimal native GLSL visualizer (`adapters/engine_native/`) early so `IVisualizerEngine` and contract tests never overfit to projectM quirks.
5. **Mandatory offline triage:** `tools/triage/` compiles and renders the raw `.milk` collection headlessly on Mesa `llvmpipe`, blocks load failures and blank/blown-out/flat/frozen/NaN frames, splits the rest into `tv-safe` and `desktop-only` by a static complexity score read from the `.milk` text (custom shaders, blur levels, per-pixel equations, custom waves and shape instances), and writes a curated `manifest.json` with those tiers. Tiering never reads host timings, so the same presets and flags give a byte-identical manifest on any machine; load and median render CPU times go to a separate advisory timings file. The app ships only the curated allowlist. Tier rules, the complexity score, and the manifest schema live in `docs/design.md` (Graphics and engine boundary).
6. **Gated future `NativeShaderEngine`:** invest in a full custom GLSL ES 3.0 preset engine and `.milk` transpiler only if one of these objective triggers occurs:
   - More than 25% of the `tv-safe` curated pack misses the 60 FPS budget on Fire TV even at minimum adaptive internal scale.
   - `libprojectM` GLES 3.0 shader translation fails systematically on target Android/Fire TV drivers.
   - Deterministic frame-time or RNG control cannot be achieved even with a small pinned patch.
   - Upstream `libprojectM` becomes unmaintained and blocks platform upgrades.

   If triggered, `ProjectMEngine` remains the golden-frame oracle for validating transpiled `.milk` presets via SSIM.

## Milestone 0 verification items

Before locking v1 preset packaging, M0 must verify on `libprojectM` v4.1.x:
- `projectm_opengl_render_frame_fbo` and explicit frame-time injection work without reading wall time.
- Expression evaluator RNG seeding (patch cleanly in the pinned submodule if absent).
- HLSL-to-GLSL translation failure rate under `ENABLE_GLES`.
- Frame hitch duration from synchronous shader compilation on preset switch, and mitigation via preloading.
- Mesh-size CPU cost and 720p internal resolution frame times on real Fire TV hardware.

## Milestone 0 results (v4.1.8, 2026-12-15)

The submodule pins the `v4.1.8` tag. `third_party/patches/projectm-v4.1.8-deterministic-fbo.patch` is applied to a copy in the build tree, so the submodule stays pristine.

- **FBO rendering and frame time:** v4.1.x has neither `projectm_opengl_render_frame_fbo` nor `projectm_set_frame_time`. Both exist only on upstream `master` (unreleased 4.2). `TimeKeeper` reads `high_resolution_clock` (including once in its constructor) and preset transitions read `system_clock`. The patch backports both functions with upstream's signatures, drives transitions from the frame time as `master` does, and removes the constructor's clock read.
- **RNG seeding:** randomness came from `std::random_device` (hue offsets, transition values, transition and random-texture choice), `system_clock` (noise textures), `srand(time(nullptr))` (shader `rand_preset`/`rand_frame`), and a process-global Mersenne Twister in projectm-eval (`rand()` in expressions). Output depended on the start time and on what had run earlier in the process. The patch draws all of these from C `rand()` and drops `srand(time)`. `ProjectMEngine` calls `std::srand(seed)` before creating projectM and before each preset load. Two engines fed the same PCM and `FrameTime` sequence produce bit-identical frames on llvmpipe, cross-fades included.
- **Surfaceless FBO bug:** `BlurTexture::Update` saves the bound framebuffer after resizing its own FBO, which leaves framebuffer 0 bound, so custom shapes and waves draw to framebuffer 0. With a window surface this is a one-frame glitch. Without one it raises `GL_INVALID_FRAMEBUFFER_OPERATION`, which hit 157 of 200 sampled presets (every one that uses blur). The patch saves the binding first.
- **Windows entry points (added 2026-12-16, #55):** on Windows libprojectM calls OpenGL through GLEW and expects the host to initialize it. GLEW is linked statically into `projectM-4.dll`, so the patch calls `glewInit()` in `projectm_create()` (`_WIN32` only).
- **Bass scale (added 2026-12-20, #113):** projectM divides its bass level by the level's own recent average, which cancels a filter on the input. The patch adds `projectm_set_bass_scale()`, which scales `bass` and `bass_att` around 1 after that division, for the "Reaction to bass" setting. It is our own addition, not a backport. At the default of 1 the values are untouched.
- **Steps that are not shown (added 2026-12-23, #201):** MilkDrop's feedback is defined per frame, so `ProjectMEngine` runs it at a fixed 60 steps per second (see "MilkDrop steps" in `docs/design.md`), which is two per frame at 30 fps. The patch adds `projectm_opengl_advance_frame()`, which runs a frame without the final composite. It is our own addition, not a backport.
- **Loading in two parts (added 2026-12-29, #284):** `projectm_load_preset_file()` does everything on the render thread. The patch adds `projectm_prepare_preset_file()`, which validates regular files without blocking, parses the file, and translates only shaders enabled by the preset's version without OpenGL or `rand()` (so it can run on a background worker once static shaders are initialized, even across engine teardown), and `projectm_load_prepared_preset()`, which does the rest while containing exceptions at the C API boundary. It also rejects identifiers that exceed `HLSLTokenizer`'s 256-byte buffer instead of overflowing it. To translate ahead, it has to guess how the preset's textures are declared, which is known for sure only once they are loaded; if the guess was wrong, loading translates again. It is our own addition, not a backport. `ProjectMEngine` loads every preset this way, so there is one path to test.
- **HLSL to GLSL under `ENABLE_GLES`:** in a seeded sample of 200 presets from `assets/presets.zip` on llvmpipe, 199 loaded and 4 composite shaders failed HLSL parsing. projectM replaces failed shaders with its default shader and reports nothing through the C API (only `MILKDROP_PRESET_DEBUG` builds log it), so `tools/triage/` needs a hook to count fallbacks. The first triage version does not count them yet: a preset with a failed shader is blocked only if its output is black, blown out, flat, or frozen.
- **Preset switch hitch:** `projectm_load_preset_file` parses and compiles shaders synchronously: p50 21 ms, p95 42 ms, max 258 ms on llvmpipe at 320x180. Since #284 the next preset is read and translated ahead. Compiling its GL programs still happens on the render thread.
- **Not measured yet:** mesh-size CPU cost and 720p frame time on Fire TV hardware (`./x hw`, M4 and M5).

This is the small pinned patch allowed above, so no `NativeShaderEngine` trigger fires. Moving to upstream 4.2 should shrink the patch to the RNG, blur, bass scale, hidden step, prepared preset, and possibly GLEW hunks.

## Consequences

- Immediate, verifiable compatibility with thousands of community `.milk` presets.
- Clean exit path if projectM ever hits a hard mobile/TV ceiling, without rewriting `core/`, `app/`, `ui/`, or audio adapters.
