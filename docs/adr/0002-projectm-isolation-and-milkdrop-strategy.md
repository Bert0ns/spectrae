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
5. **Mandatory offline triage:** `tools/triage/` compiles and renders the raw `.milk` collection headlessly on Mesa `llvmpipe`, flags shader failures, blank/blown-out/NaN frames, and relative render cost, and writes a curated `manifest.json` with tiers (`tv-safe`, `desktop-only`, `blocked`). The app ships only the curated allowlist.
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

## Consequences

- Immediate, verifiable compatibility with thousands of community `.milk` presets.
- Clean exit path if projectM ever hits a hard mobile/TV ceiling, without rewriting `core/`, `app/`, `ui/`, or audio adapters.
