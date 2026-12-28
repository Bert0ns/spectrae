# ADR-0001: C++20 core with SDL3 native host

- **Status:** Accepted
- **Date:** 2026-12-15

## Context

The previous prototype on the `legacy` branch used Flutter with `libprojectM` bound over FFI and custom platform texture plugins (`FlTextureGL` on Linux, native `Surface` on Android). That architecture failed performance and maintainability targets:

- The Linux texture plugin saved and restored 15 OpenGL states and rendered synchronously on Flutter's raster thread, stalling both visuals and UI animations.
- Windows plugin builds repeatedly broke and were eventually dropped.
- Every new platform required custom graphics bridge glue between the UI framework and OpenGL.

Spectrae targets 60 FPS across Linux, Windows, Android phones, and low-end Fire TV sticks with strong OOP module boundaries and fast, scriptable builds for AI agents.

## Decision

Build Spectrae with a modular **C++20 core (`namespace spectrae`)** and **SDL3** as the native window, input, and OpenGL / OpenGL ES host across Linux, Windows, Android (`SDLActivity`), and Fire TV.

- Rendering writes straight to the native EGL or WGL surface (with one internal offscreen FBO for adaptive resolution scaling). No UI framework texture bridge sits between the renderer and the display.
- UI overlays render in the same GL context (lightweight Immediate/retained overlay supporting mouse, touch, and D-pad focus) so desktop, mobile, and TV share one UI codebase and one headless gallery renderer.
- Android Kotlin code under `hosts/android/` is restricted to permissions, audio capture, the system file pickers, launch intents, the Back callback, JNI (with a single push call into a lock-free ring buffer), and a thin screen reader bridge that exposes nodes computed in C++ to Android's accessibility framework (#97).
- Toolchains and dependencies are pinned via `CMakePresets.json`, version-pinned CMake `FetchContent` for Catch2, SDL3, and Dear ImGui backed by `SPECTRAE_DEPS_CACHE`, Gradle wrapper with pinned NDK and AGP versions, and a pinned `libprojectM` git submodule. `SPECTRAE_DEPS_CACHE` defaults to `~/.cache/spectrae-deps` on POSIX and `%LOCALAPPDATA%/spectrae-deps` on Windows. No `sudo` or `vcpkg` bootstrap is required on the build path.
- Windows builds use native **MSVC** on GitHub Actions `windows-latest` (and optional native host runs), not `llvm-mingw` cross-compilation from WSL, to avoid ABI and linker debugging traps for autonomous agents.

## Alternatives considered

- **Rust + wgpu:** cannot embed `libprojectM` without heavy C++ FFI glue or rewriting a full MilkDrop engine first; `wgpu`'s GLES backend hits driver bugs on older Mali and PowerVR TV GPUs; less aligned with the requested OOP design.
- **TypeScript + WebGL2 (Butterchurn) in WebView / Tauri / Tizen:** adds WebView compositing overhead on weak Fire TV GPUs and requires offline conversion of `.milk` presets with incomplete coverage. Kept only as an optional future option for a standalone Samsung Tizen LAN receiver.
- **Flutter / Godot / Kotlin Multiplatform:** reintroduces an engine-to-texture bridge across platforms.

## Consequences

- Zero texture-bridge overhead and unified C++20 rendering across all v1 platforms.
- Direct offscreen EGL rendering via `SDL_VIDEODRIVER=offscreen` on Mesa `llvmpipe` works natively inside WSL and Linux CI.
- Build caching with `ccache` or `sccache`, shared `FetchContent` source caching in `SPECTRAE_DEPS_CACHE`, and Gradle caching keep incremental C++ builds under 30 seconds. Linux builds also apply `nice -n 15`, `ionice -c 3`, capped `-j`, and `~/.cache/spectrae-build.lock` serialization across worktrees, while `./x doctor` checks required tools.
