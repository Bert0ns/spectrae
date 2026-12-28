# Agent guidelines

AI coding agents write most of this repo. Read this first.

## Ground rules

- Chat in the user's language, Italian or English. Everything in the repository is in English: code, identifiers, comments, docs, commits, issues, and PRs. The only Italian is the app's translations ([ADR-0010](docs/adr/0010-ui-language-in-the-source.md)) and the tests that check them.
- Before you start, read [`docs/design.md`](docs/design.md). Also read:
  - UI, copy, or input: [`docs/ui/spec.md`](docs/ui/spec.md).
  - A decision that looks wrong or limiting: its ADR in [`docs/adr/`](docs/adr/).
  - Releases and packages: [`docs/releasing.md`](docs/releasing.md). Play listing: [`docs/play/`](docs/play/README.md).
- If a change contradicts one of these, update it (and the matching ADR) in the same PR.
- Keep everything headless and agent-operable: no interactive prompts, zero external costs, free OSS dependencies and GitHub Actions only.
- Spectrae is `AGPL-3.0-only` ([ADR-0005](docs/adr/0005-agpl-3-only-license.md)). Add only AGPL-compatible dependencies, with libraries pinned to a version or commit. Source files need no license header.
- From WSL, prefer `adb.exe` over `adb` when available.

## Workflow

1. **Spec first.** Define or update the behavior in `docs/design.md`, `docs/ui/spec.md`, or an ADR.
2. **Issues.** Split the spec into small GitHub issues with the expected behavior and its checks. Work that needs several PRs gets a parent issue labeled `milestone`, with a spec link, the work order, sub-issues, and "Done when" criteria. File what you discover later as sub-issues too. Close the parent only when every criterion holds. A task that fits one PR needs no parent.
3. **Threads.** In T3 Code, run each issue in its own top-level thread in a worktree, not a subagent. Reviews can run as delegated tasks.
4. **Parallel work.** Run at most 3 implementation worktrees, plus 1 or 2 read-only review or merge agents. Give each one separate modules. Issues that edit the same large file, such as `desktop_controller.cpp`, `layout_sheets.cpp`, `scene_registry.cpp`, or either host's `main.cpp`, run one after the other. Build only through `./x`, which queues builds across worktrees, caps jobs, and shares `ccache`.
5. **Pull requests.** Open one PR per issue with `Closes #<n>`, never a PR without an issue. Never push to `master`: nothing on GitHub blocks it.
6. **Merge.** Only the user approves a merge. Approval covers the PRs or the batch they named, nothing later. Merge when every check passes and every review finding is fixed or answered. Squash-merge.
7. **Clean up.** After the merge, delete the local and remote branch only if no active thread, worktree, or open PR uses it and its tip is the merged PR's head. Check with `gh pr list --state merged --head <branch> --json number,headRefOid`, because `git branch --merged` misses squash merges. Never delete `master`, unmerged work, or the main checkout's `.git/modules`, which the worktrees' submodules use.

### Delegation and waiting

- **Waiting:** never poll CI or another thread with `sleep`, loops, or repeated checks: every wake-up sends the whole context to the model again. In T3 Code, exactly one thread watches a PR: the coordinator if there is one, otherwise the author. It calls `watch_pull_request` after the push and ends its turn. Every other thread or delegate reports the PR URL, head SHA, and check state, then stops. Outside T3 Code, run one blocking `gh pr checks <n> --watch`.
- **Waves:** start independent delegates together and act when all are done. Act on an early result only if it blocks or changes the others. Otherwise end the turn without re-reading state.
- **Briefs and reports:** give a delegate the issue, the spec sections it needs, and one focused task. Report passed checks in a line, failures in detail.
- **Fixes and rebases** go back to the author's thread, in the same worktree. Start a new thread only if the author ran out of quota or failed. Cancel delegates you replace or no longer need, so that none resumes later.
- **Coordinators** write no code and run on a Senior model at low effort (Codex Sol 6.2 at medium), in one thread per wave of work. Before it closes, write its decisions and discoveries in the parent issue, or in the issues of the wave.

## Architecture

- Name: **Spectrae**. C++ namespace: `spectrae`. Android id: `io.github.bert0ns.spectrae`.
- `./x lint-deps` enforces the module boundaries. `core/` depends on nothing, `ports/` on `core/`, `app/` on both. `adapters/` see `core/` and `ports/`, never each other, except the shared GL header target `spectrae_gl_api`. `ui/` sees `core/`, `ports/`, and `app/`. Only `hosts/` and `tools/` use concrete adapters.
- Keep `libprojectM` headers inside `adapters/engine_projectm/` and link it dynamically (LGPL-2.1 `.so`/`.dll`). Never use its playlist library: `core/` owns the catalog and scheduler ([ADR-0002](docs/adr/0002-projectm-isolation-and-milkdrop-strategy.md)).
- Kotlin (`hosts/android/`) is a thin shell: permissions, audio capture, the system file pickers, launch intents, the Back callback, the JNI bridge, and `ScreenReaderBridge.kt`, which only translates nodes and actions computed in C++. Keep all other logic in C++20.
- Stay store-compliant: no foreground service, `MediaProjection`, or notification permission ([ADR-0003](docs/adr/0003-audio-capture-and-platform-fallbacks.md)). `./x android` checks the APK's manifest. `adb appops` helpers belong only under `./x dev`, which is still a stub.

### Add an adapter

Example: `adapters/audio_wasapi/`. `adapters/media_windows/` shows a minimal one.

1. Use the interface in `ports/`. Add one only when no port fits.
2. Create `adapters/<name>/` with its own CMake target, linked to `spectrae_ports` and privately to `spectrae_warnings`. Add it to `adapters/CMakeLists.txt`, behind a platform condition if needed. Keep platform and library headers out of public headers.
3. If it has logic of its own, put the system API behind a small backend that tests can replace, like `IWasapiBackend`.
4. Test it in `tests/contract/` and register the test in `tests/CMakeLists.txt`. Audio sources and engines run the shared contract (`audio_source_contract.hpp`, `visualizer_engine_contract.hpp`), as `test_audio_wasapi_contract.cpp` does.
5. Wire it in `hosts/`, with a fallback for when it is unavailable. Update the module table and platform section in `docs/design.md`.

### Add a setting

Example: `frame_limit_fps`, from storage to screen.

1. Add the field and its default to `core/include/core/user_settings.hpp`, and its valid range to `validated()`.
2. Read and write it in `adapters/settings_json/src/settings_json_store.cpp`. Old files must still load. Add it to `changed_settings()` in `tests/contract/test_settings_store_contract.cpp`, and test bad values.
3. If it changes playback, set it on `Director` twice: at startup in `apply_settings()` (`hosts/desktop/src/settings_keeper.cpp`, used by both hosts), and live when the controller handles the action (step 4).
4. Add the field and action to `ui/include/ui/ui_state.hpp`, the row to `ui/src/layout_sheets.cpp`, and the texts to `ui/include/ui/words.hpp`. Handle the action in `hosts/desktop/src/desktop_controller.cpp`, copy the value into `UiState`, and compare it in `same_overlay_content()`, or the row will not redraw.
5. Test it in `tests/unit/test_desktop_controller.cpp`, update the TV focus order in `tests/unit/test_android_tv_input.cpp`, show it in a gallery scene, and add it to the Settings table in `docs/ui/spec.md`.

### Add a UI scene

Example: `settings_scrolled` in `ui/src/scene_registry.cpp`.

1. Add a `SceneSpec` to `default_scenes()` for each new screen or state that looks different, and update the scene count in `tests/unit/test_ui_layout.cpp`.
2. Write each text as a whole `ui::Phrase` in English and Italian in `words.hpp`, never glued from pieces. For a scene with many words, add its id to `kItalian` in `scene_registry.cpp`: the gallery then repeats it in Italian, which also counts toward the total.
3. Lay it out in `compute_layout()`, the single source for drawing, input, focus, and TalkBack. Give every control an accessible label.
4. Run `./x build` and `./x gallery`, and look at the images for phone, desktop, and TV. Passing lints do not prove that it looks right.

## Code quality

New code follows these rules. Explain any exception in the PR.

### Design and errors

- Make the smallest complete change. No speculative options, layers, or wrappers. An interface needs a module boundary or a second real implementation.
- Give each type and function one job. Return early. Fix causes, never hide them behind a null check, retry, or delay.
- Unify duplicated rules at once, similar code only when it changes for the same reason. Delete dead and commented-out code. Link every `TODO` to an issue.
- Own resources with RAII, including GL objects, threads, and library handles. No owning raw pointers, except a handle that must cross a C API or JNI. Say in the header which thread may call what, and who outlives whom.
- Put units in names (`delta_seconds`, `p95_ms`, `frame_limit_fps`). Prefer enums and small structs to boolean flags and loose numbers. Mark results that must not be ignored `[[nodiscard]]`. Comment why, not what.
- Expected failures are return values: `false`, `std::optional`, or a result type with a reason. `core/`, `app/`, and `adapters/` never write user-facing text; `ui/` and `hosts/` choose the words.
- Throw only for broken invariants and failed setup, such as a shader that does not compile. Catch only where you can recover or report, as the hosts do when they fall back to another engine. No exception may leave a thread, a C callback, or a JNI function.
- Check all outside data (files, intents, presets, audio) where it enters. Bad data never crashes the app or destroys what the user stored: a bad setting gets its default, and a corrupt settings file is kept as `.bad`.

### Determinism

- No wall clock, global randomness, or global audio device in `core/`, `app/`, or `adapters/engine_*`. Inject `IClock`, `IRng`, and `IAudioSource`. In the app, only `hosts/` read real time. The one exception is libprojectM's `rand()`, which `ProjectMEngine` seeds.
- The same seed, inputs, and `FrameTime`s give the same result. Never depend on the order of an unordered container or on mutable static state.
- Behavior follows time, never the number of frames: it must look the same at 30, 60, and 180 fps.

### Performance and threads

- **Render loop:** add no wait for a file, the audio thread, or the GPU (no `glFinish` in a loop that presents). Load and save on another thread, as `SettingsKeeper` and `BackgroundImages` do. Loading a preset, saving likes, and import and export still block; do not copy them. Avoid allocations and string building per frame: reuse buffers.
- **Overlay:** hidden, it costs nothing. Compute the layout when the state changes, not every frame. Animate through values that the renderer reads.
- **Audio callbacks:** no locks, waits, logging, or file access, and no allocation for a normal block. Push into `core::AudioRingBuffer` and count what is dropped. It takes exactly one producer and one consumer.
- Elsewhere, prefer clear code. Measure before and after each optimization and put the numbers in the PR. `llvmpipe` timings say nothing about a real GPU.

## Tests and PR checks

Every behavior change needs a test: normal case, limits, and failures. New port implementations also need a contract test, new screens a gallery scene, and `./x` commands and scripts a test in `tests/tools/`.

- Start a bug fix with a test that fails without it. If only hardware shows the bug, say so in the PR.
- Test through public interfaces, with fixed seeds and injected time. Never sleep and hope. A test of a real thread may poll with a deadline.
- Never weaken, skip, or delete a test to make it pass. Rewrite golden images (`SPECTRAE_UPDATE_GOLDENS=1`) only for an intended change, and look at them first.

Run checks through `./x`. It prints at most 10 summary lines and writes full logs and JSON to `out/`. Run targeted checks while iterating. `test`, `gallery`, `react`, `framerate`, and `triage` do not rebuild changed code: run `./x build` with the same `--preset` first.

| Command | Use it for |
|---|---|
| `./x doctor` | Verify toolchains and print fix commands |
| `./x setup` | Once per clone, and again when `tools/githooks/` changes: install the git hooks and the pinned `clang-format`. The hooks check commits and let new worktrees reuse the main checkout's submodules |
| `./x lint-deps` | Module includes and CMake links |
| `./x format [--fix]` | Check or apply the pinned `clang-format` |
| `./x commits --title=<title>` | Check a PR title. `--range <a>..<b>` checks commits |
| `./x build [--preset <name>] [--tag T]` | Build a preset of `CMakePresets.json` (`--tag` only for releases) |
| `./x test [--filter <pattern>] [--preset <name>]` | Unit and contract tests |
| `./x gallery` | Render the UI for desktop, mobile, and TV, and run layout lints |
| `./x react` | Audio reactivity and frame sanity against fixtures |
| `./x framerate [--filter <text>]` | Compare the bundled presets at 30, 120, and 180 fps with 60 (minutes) |
| `./x triage` | Grade the MilkDrop presets for the pack |
| `./x screenshots [--filter <text>]` | Render the pictures of the README, website, Play listing, and UI spec again (minutes) |
| `./x check` | The full local PR gate: `lint-deps`, format, tool tests, `build`, `test`, `react`, `gallery` |
| `./x android [--jobs N] [--release]` | Build the `arm64-v8a` debug (or unsigned release) APK |
| `./x hw [phone\|firetv\|all]` | Hardware selftest over ADB. The phone must be unlocked and playing music. `firetv` is a stub until M5 |
| `./x release plan\|package\|checksums` | Version, package, and verify tagged releases |

Before you open a PR:

1. Read the whole diff and run `deslop`. Leave no new compiler warnings.
2. Run `./x check` once, when the PR is ready: it holds up the builds of the other worktrees. After a review fix, run again only the commands it affects. After a rebase without conflicts, CI is enough; test a resolved conflict like any other change. A change to docs or `site/` alone needs only the tool tests: `python3 -m unittest discover -s tests/tools -p "test_*.py"`.
3. Add what the change calls for:
   - `hosts/android/`, `adapters/audio_android/`, JNI, or shared C++ that Android builds: `./x android`.
   - `hosts/android/`, `adapters/audio_android/`, JNI, or a GPU backend: the `needs-hw` label and `./x hw phone`. Without a phone, say in the PR that it did not run.
   - Threads or the ring buffer: `setarch -R ./x build --preset linux-tsan`, then `setarch -R ./x test --preset linux-tsan` (without `setarch -R`, ThreadSanitizer can stop with `unexpected memory mapping`). Memory or parsing: the same with `linux-asan`, without `setarch`.
   - Engine steps, pacing, or anything timed per frame: `./x framerate`.
   - A visible UI change: `./x screenshots`. Look at each picture before committing it.
4. Get a [review](#review) and fix or answer every finding.
5. In the PR, say why, which checks ran with their results, which you skipped, and what nobody verified, such as a real device.

CI runs `./x check` on Linux and Windows, builds the debug APK, and runs `commit-format`.

### Review

- Every PR gets a `code-review`, except a few lines that change no behavior: a self-review is enough for those.
- **High risk:** threads, the ring buffer, JNI, stored user data (settings, likes, hidden and imported visuals), or a code PR with more than 500 added plus deleted lines (without generated files, fixtures, and `third_party/`). These never merge without a `code-review`, however small the change. The reviewer also checks failure paths and interactions in depth.
- The reviewer is a different model from the author, from another provider when possible, at least at the tier the change needed.
- One fresh reviewer per PR covers both axes of the skill and is never reused for another PR.
- After substantial fixes, the same reviewer must check them again: send its findings and only the new diff. If it is unavailable, give a new one the same material. Repeat only while a serious finding is open. Verify small, tested fixes yourself.

## Skills

Skills live in [`.agents/skills/`](.agents/skills/) (symlinked in `.claude/skills/`), pinned in [`skills-lock.json`](skills-lock.json) from [Bert0ns/agent-skills](https://github.com/Bert0ns/agent-skills). Read a skill's `SKILL.md` before the task it covers. Update with `npx skills update -p`; never edit in place.

| Skill | Use it for |
|---|---|
| `using-agent-skills` | Finding the skill for a task |
| `idea-refine`, `grilling` | A vague idea; a design decision to stress-test before it goes into the spec |
| `ponytail` | Keeping any code change small |
| `tdd` | Features and bug fixes, test first |
| `deslop` | Cleaning the diff before a PR |
| `code-review` | Reviewing a branch or PR |

- **Only when the user asks:** `caveman` (low-token replies), `grill-me` (starts `grilling`), `ui-council` (UI review by two models), `system-design-docs` (architecture docs), `distributed-code-audit` (whole-repo audit), `improve-codebase-architecture` (refactoring ideas), and `thermo-nuclear-code-quality-review` (very strict review).
- `unslop` runs as an editing pass only on request, but its writing rules always apply to docs, issues, commits, and PRs.
- `code-review` and `deslop` compare with `origin/master`. The standards are this file. The spec is the linked issue plus the parts of `docs/design.md`, `docs/ui/spec.md`, and the ADRs it touches.
- `tdd` tests a module's public interface without asking first.
- Issues are on GitHub, through `gh`. Skip `/setup-matt-pocock-skills`, `GLOSSARY.md`, and skills that are not installed, such as `codebase-design`.

## Model routing

| Tier | Models | Use for |
|---|---|---|
| Light | Haiku 5.5 high, Codex Luna high | Mechanical edits, formatting, build script tweaks, trivial fixes, quick lookups |
| Workers | Sonnet 5.6 high, Gemini 4 Helium high, Codex Terra | Most features and fixes, audio and preset adapters, UI scenes, tests, docs |
| Senior | Opus 5.6 low, Gemini 4 Neon low, Codex Sol 6.2 medium, Codex Astra 6.3 low | Features across modules, tricky UI or controller logic, unclear bugs, non-trivial reviews, orchestration |
| Strong | Opus 5.6 medium/high, Gemini 4 Neon medium/high, Codex Sol 6.2 high, Codex Astra 6.3 medium | Engine isolation, adaptive resolution, ring buffer and threads, GL/GLES backend, JNI capture, design decisions, performance, intermittent bugs, worker escalations |

- Choose the higher tier when two fit. Start Strong at medium, which suits moderate logic and debugging on a real device. Keep high for the hardest work.
- Give Gemini 4 Helium high simpler worker tasks than Sonnet 5.6 high.
- After one failed attempt, move up one tier; work a Worker got wrong may go straight to Strong. Once a stronger model has settled the design, repetitive work goes back to Workers. If a model is out of quota, use another in the same tier.
- Editing `docs/design.md` alone takes a Worker. A new design decision takes a Strong model.

## Commits and pull requests

Every commit subject and PR title must pass `commit-format`: `type(scope): subject`, at most 72 characters, imperative, lowercase after the colon, no final period, `!` before `:` for breaking changes. Start the subject with a verb, never a class name such as `Director`.

- The hooks from `./x setup` check every commit. Never skip them with `--no-verify`. They do not see the PR title: run `./x commits --title="<title>"` before you open the PR.
- Types: `feat`, `fix`, `docs`, `test`, `refactor`, `perf`, `build`, `ci`, `chore`.
- Scopes (listed in `tools/xlib/commits.py`): `core`, `ports`, `app`, `engine`, `audio`, `render`, `ui`, `desktop`, `android`, `triage`, `tools`, `skills`. Omit the scope for a repo-wide change; CI rejects others.
- Body: explain why, follow the `unslop` rules, and cite the issue.
- Never credit an AI agent in commits or PRs: no `Co-Authored-By` trailer (CI rejects it) and no "Generated with" line, even if your tool adds one.

## Layout

- `core/`: pure C++20 domain (`AudioFeatures`, clock, RNG, `PresetCatalog`, `Scheduler`, `AudioRingBuffer`, `UserSettings`, JSON).
- `ports/`: interface headers only (`IAudioSource`, `IVisualizerEngine`, `IPresetRepository`, `ISettingsStore`, `IMediaControl`, `IFrameSink`, `IClock`, `IRng`).
- `app/`: use cases (`Session`, `Director`), adaptive resolution, frame pacing.
- `adapters/`: `engine_projectm/`, `engine_native/`, `audio_pulse/`, `audio_wasapi/`, `audio_android/`, `media_android/`, `media_windows/`, `render_gl/`, `preset_manifest/`, `settings_json/`.
- `ui/`: UI state, layout, texts, gallery scenes.
- `hosts/`: composition roots. `desktop/` also holds the controller and GL overlay that `android/` shares.
- `tools/`: offline CLIs (`gallery/`, `react/`, `triage/`), pack and asset scripts, and `xlib/`, the code behind `./x`.
- `tests/`: `unit/`, `contract/`, `golden/`, `tools/`.
- `site/`: the website. Its contact form posts to the maintainer's backend in another repository ([ADR-0008](docs/adr/0008-contact-form-shared-backend.md)).
- `fixtures/`, `assets/`, `third_party/`, `docs/`.
