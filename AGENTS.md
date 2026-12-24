# Agent guidelines

AI coding agents write most of this repo. Read this first.

## Ground rules

- English only: code, identifiers, comments, docs, commits, and issues.
- Read [`docs/design.md`](docs/design.md) before starting. If a change contradicts it, update `docs/design.md` and the matching ADR in `docs/adr/` in the same PR.
- Keep everything headless and agent-operable: no interactive prompts, zero external costs, free OSS dependencies and GitHub Actions only.
- Spectrae is `AGPL-3.0-only` ([ADR-0005](docs/adr/0005-agpl-3-only-license.md)). Add only AGPL-compatible dependencies; source files need no license header.
- Prefer `adb.exe` over `adb` from WSL when available.

## Workflow: spec, issues, pull requests

1. Define or update the spec in [`docs/design.md`](docs/design.md) (and `docs/adr/`).
2. Break the spec into small, trackable GitHub issues.
3. Open **one PR per issue** and link it (`Closes #<n>`). Never open a PR without a GitHub issue.
4. In T3 Code, run each issue in its own top-level thread in a worktree (not a subagent). Reviews can run as delegated tasks; only delegate a re-check after substantial review changes (skip it for small, test-covered fixes).
   - Concurrency sweet spot (measured on the workstation): up to 3 parallel implementation worktrees on disjoint modules, plus 1–2 read-only review/merge agents. All builds go through `./x`, which serializes them with `flock`, caps jobs, and uses the shared `ccache`.

## Architecture rules

- Name: **Spectrae**, C++ namespace: `spectrae`, Android id: `io.github.bert0ns.spectrae`.
- Enforce module boundaries (`core`, `ports`, `app`, `adapters`, `ui`, `hosts`) with `./x lint-deps`.
- Keep `libprojectM` headers strictly inside `adapters/engine_projectm/`, linked dynamically (LGPL-2.1 `.so`/`.dll`). Never use projectM's playlist library; `core/` owns catalog and scheduler.
- No wall-clock or global audio reads in `core/`, `app/`, or `adapters/engine_*`. Always inject `IClock`, `IRng`, and `IAudioSource`.
- Limit Android Kotlin (`hosts/android/`) to permissions, audio capture, the JNI ring-buffer bridge, and the thin screen reader bridge (`ScreenReaderBridge.kt`, which only translates nodes and actions computed in C++). Keep all other logic in C++20.
- Stay store-compliant by default: no foreground service, `MediaProjection`, or notification permission ([ADR-0003](docs/adr/0003-audio-capture-and-platform-fallbacks.md); `./x android` checks the APK's manifest). Keep `adb appops` helpers under `./x dev` only.

## Checks

Run checks through `./x` (at most 10 summary lines; full logs and JSON in `out/`). Run targeted checks while iterating, and `./x check` before opening a PR.

- `./x doctor`: verify toolchains and print fix commands.
- `./x setup`: install the git hook that lets new worktrees reuse the main checkout's submodules (once per clone).
- `./x lint-deps`: verify module include and CMake link boundaries.
- `./x build [--preset <name>] [--tag T]`: build C++ targets with `CMakePresets.json` and local caches (`--tag` only for releases).
- `./x test [--filter <pattern>]`: run deterministic unit and contract tests.
- `./x gallery`: render headless UI gallery (desktop, mobile, TV) and run layout lints.
- `./x react`: verify headless audio reactivity and frame sanity against fixtures.
- `./x framerate [--filter <text>]`: compare the bundled presets at 30, 120, and 180 fps with 60 fps (minutes).
- `./x screenshots [--filter <text>]`: render the pictures of the README, website, Play listing, and UI spec again after a UI change (minutes). Look at each before committing it.
- `./x check`: full local PR gate (`lint-deps`, format, `build`, `test`, `gallery`, `react`).
- `./x android [--jobs N] [--release]`: build the `arm64-v8a` debug (or unsigned release) APK from `hosts/android/` (Gradle + NDK, throttled like `./x build`).
- `./x release plan|package|checksums`: version, package, and verify tagged releases (see [`docs/releasing.md`](docs/releasing.md)).
- `./x hw [phone|firetv|all]`: batched hardware selftests over ADB (phone: unlocked, music playing; `out/hw_phone.json`; `firetv` is M5). PRs touching `hosts/android/`, `adapters/audio_android/`, JNI, or GPU backends get the `needs-hw` label.

## Skills

Skills live in [`.agents/skills/`](.agents/skills/) (symlinked in `.claude/skills/`), pinned in [`skills-lock.json`](skills-lock.json) from [Bert0ns/agent-skills](https://github.com/Bert0ns/agent-skills). Update via `npx skills update -p`; never edit in place.

- Start and discovery: `using-agent-skills`, `caveman` (low-token responses).
- Design and planning: `idea-refine`, `grilling` / `grill-me`, `system-design-docs`.
- Implementation: `tdd`, `ponytail`, `deslop`, `unslop`.
- Review and audits: `code-review`, `ui-council`, `improve-codebase-architecture`, `distributed-code-audit`, `thermo-nuclear-code-quality-review`.

## Model routing

| Tier | Models | Use for |
|---|---|---|
| Light | Haiku 5.5 high, Codex Luna high | Mechanical edits, formatting, build script tweaks, trivial fixes, quick lookups |
| Workers | Sonnet 5.6 high, Gemini 4 Helium high | Features, fixes, audio/preset adapters, UI scenes, tests, docs |
| Senior | Opus 5.6 low, Gemini 4 Neon low | Tasks needing slightly higher intelligence than Workers (cross-module features, tricky UI/controller logic, non-trivial reviews, orchestration) |
| Strong | Opus 5.6 medium/high, Gemini 4 Neon medium/high | Engine isolation, adaptive resolution, lock-free ring buffer, GL/GLES backend, JNI capture, design decisions, perf work, worker escalations |

- Give simpler worker tasks to Gemini 4 Helium high than Sonnet 5.6 high. Use Opus 5.6 medium for moderate logic and real-device debugging; use Opus 5.6 high or Gemini 4 Neon for the hardest work.
- Run `code-review` with a different model (and provider when possible) at the tier matching the change. Updating `docs/design.md` alone takes a worker; new design decisions take a strong model; re-checking substantial review fixes takes a worker (skip delegated re-checks for small, test-covered fixes).

## Commits and pull requests

Commit subjects and PR titles must match `commit-format`: `type(scope): subject` (<= 72 chars, imperative, lowercase after colon, no trailing period, `!` before `:` for breaking changes).

- Types: `feat`, `fix`, `docs`, `test`, `refactor`, `perf`, `build`, `ci`, `chore`.
- Scopes: `core`, `ports`, `app`, `engine`, `audio`, `render`, `ui`, `desktop`, `android`, `triage`, `tools`, `skills` (omit if repo-wide).
- Body: explain why, follow `unslop`, and reference the GitHub issue. Every commit in a PR must match the format.
- Never add AI Co-Authored-By trailers to commits.

## Layout

- `core/`: pure C++20 domain (`AudioFeatures`, `Clock`, `Rng`, `PresetCatalog`, `Scheduler`, `UserSettings`, JSON).
- `ports/`: interface headers only (`IAudioSource`, `IVisualizerEngine`, `IPresetRepository`, `ISettingsStore`, `IMediaControl`, `IFrameSink`, `IClock`).
- `app/`: use cases (`Session`, `Director`), depends on `core/` and `ports/`.
- `adapters/`: `engine_projectm/`, `engine_native/`, `audio_pulse/`, `audio_wasapi/`, `audio_android/`, `media_android/`, `media_windows/`, `render_gl/`, `preset_manifest/`, `settings_json/`.
- `ui/`: UI state, layout, gallery scenes, depends on `app/` and `ports/`.
- `hosts/`: composition roots (`desktop/`, `android/`).
- `tools/`: offline CLIs (`triage/`, `golden/`).
- `site/`: the website; its contact form posts to the maintainer's backend in another repository ([ADR-0008](docs/adr/0008-contact-form-shared-backend.md)).
- `tests/`: `unit/`, `contract/`, `golden/`, `tools/`.
- `fixtures/`, `assets/`, `third_party/`, `docs/{design.md,adr/,ui/}`, `x`.
