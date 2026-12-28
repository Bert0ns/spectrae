# Agent guidelines

## Ground rules

- Chat in the user's language, Italian or English. Write everything in the repository in English. Only the app's translations ([ADR-0010](docs/adr/0010-ui-language-in-the-source.md)) and their tests are Italian.
- Read [`docs/design.md`](docs/design.md) before starting, and [`docs/ui/spec.md`](docs/ui/spec.md) before UI work. If a change contradicts them or an ADR in [`docs/adr/`](docs/adr/), update both in the same PR.
- Keep everything headless and agent-operable: no interactive prompts, no external costs, only free OSS dependencies and GitHub Actions.
- Spectrae is `AGPL-3.0-only` ([ADR-0005](docs/adr/0005-agpl-3-only-license.md)). Add only AGPL-compatible dependencies, pinned to a version or commit. Source files need no license header.
- From WSL, prefer `adb.exe` over `adb`.

## Workflow

1. Define or update the spec, then split it into small GitHub issues with their checks. Work that needs several PRs gets a parent issue labeled `milestone`, with a spec link, work order, sub-issues, and "Done when" criteria. Add later discoveries as sub-issues. Close it only when every criterion holds.
2. In T3 Code, run each issue in its own top-level thread in a worktree. Reviews can run as delegated tasks.
3. Run at most 3 implementation worktrees, on separate modules, plus 1 or 2 read-only agents. Issues that edit the same large file (`controller.cpp`, `layout_sheets.cpp`, `scene_registry.cpp`, a host's `main.cpp`) go one after the other.
4. Open one PR per issue, with `Closes #<n>`. Never push to `master`: GitHub does not stop you.
5. Merge only when every check has passed and every finding is fixed or answered, using squash. A coordinator may merge the PRs in its wave without asking first, and notifies the user after each merge. Any other agent merges only with the user's OK, which covers only the PRs or batch they named.
6. After a merge, delete the branch, locally and on GitHub, only if no active thread, worktree, or open PR uses it and its tip is the merged PR's head. Check with `gh pr list --state merged --head <branch> --json number,headRefOid`, because `git branch --merged` misses squash merges. Never delete the main checkout's `.git/modules`: the worktrees' submodules use it.

## Waiting and delegating

- Never poll CI or another thread with `sleep`, loops, or repeated checks. In T3 Code, one thread watches each PR: the coordinator if there is one, otherwise the author. It calls `watch_pull_request` after the push and ends its turn. Elsewhere, run one blocking `gh pr checks <n> --watch`.
- Every other thread or delegate reports the PR URL, head SHA, and state of the checks, then stops.
- Start independent delegates together and act when all are done. If one finishes early, act only if its result blocks or changes the others. Otherwise end the turn without reading state again.
- Give a delegate the issue, the relevant spec sections, and one focused task. Summarize checks that passed and quote the output of those that failed.
- Send fixes and rebases to the author's thread, in the same worktree, unless it ran out of quota or failed. Cancel delegates you no longer need.
- A coordinator writes no code and runs on a Senior model at its lowest listed effort, in one thread per wave of work. Before it closes, it writes decisions and discoveries in the issues.

## Architecture

- Name: **Spectrae**. C++ namespace: `spectrae`. Android id: `io.github.bert0ns.spectrae`.
- `./x lint-deps` enforces the module boundaries in `docs/design.md`. `core/`, `ports/`, `app/`, and `ui/` never see an adapter, and adapters never see each other, except the shared GL header target `spectrae_gl_api`. `shell/` sees only that target and `adapters/preset_manifest/`. Only `hosts/` sees `shell/`, and the two hosts never see each other.
- Keep `libprojectM` headers inside `adapters/engine_projectm/` and link it dynamically (LGPL-2.1). Never use its playlist library: `core/` owns the catalog and scheduler ([ADR-0002](docs/adr/0002-projectm-isolation-and-milkdrop-strategy.md)).
- Kotlin (`hosts/android/`) only handles permissions, audio capture, file pickers, launch intents, the Back callback, the JNI bridge, and `ScreenReaderBridge.kt`, which translates nodes and actions computed in C++. All other logic is C++20.
- Stay store-compliant: no foreground service, `MediaProjection`, or notification permission ([ADR-0003](docs/adr/0003-audio-capture-and-platform-fallbacks.md)). `adb appops` helpers belong only under `./x dev`, which is still a stub.

**Add an adapter** (example: `adapters/audio_wasapi/`; minimal: `adapters/media_windows/`)

1. Use an interface in `ports/`. Give the adapter its own CMake target, added to `adapters/CMakeLists.txt`. Keep platform headers out of public ones, and system calls behind a backend that tests can replace, like `IWasapiBackend`.
2. Test it in `tests/contract/`. Audio sources and engines run the shared contract there.
3. Wire it in `hosts/`, with a fallback for when it is unavailable.

**Add a setting** (example: `frame_limit_fps`)

1. Add the field, default, and range to `core/include/core/user_settings.hpp` and `validated()`. Store it in `settings_json_store.cpp`: old files must still load. Extend `test_settings_store_contract.cpp`.
2. If it changes playback, set it on `Director` both in `apply_settings()` (startup) and when the controller handles the action (live).
3. Add the state and action to `ui_state.hpp`, the row to `layout_sheets.cpp`, and the texts to `words.hpp`. Handle it in `shell/src/controller.cpp` and compare it in `same_overlay_content()`, or the row will not redraw.
4. Update the controller tests, the TV focus order in `test_android_tv_input.cpp`, a gallery scene, and the Settings table in `docs/ui/spec.md`.

**Add a UI scene** (example: `settings_scrolled` in `scene_registry.cpp`)

1. Add a `SceneSpec` for each state that looks different, and update the count in `test_ui_layout.cpp`. List scenes with many words in `kItalian` too.
2. Write each text as a whole `ui::Phrase` in English and Italian, never glued from pieces. Give every control an accessible label.
3. Run `./x build` and `./x gallery`, then look at the images for phone, desktop, and TV.

## Code quality

Explain any exception in the PR.

- **Design:** make the smallest complete change, without speculative options or layers. An interface needs a module boundary or a second real implementation. Give each type and function one job. Fix causes, never hide them behind a null check, retry, or delay. Unify duplicated rules, delete dead code, and link every `TODO` to an issue.
- **C++:** own resources with RAII. Raw owning pointers may only cross a C API or JNI. Say in the header which thread may call what. Put units in names (`delta_seconds`). Prefer enums to boolean flags. Comment why, not what.
- **Errors:** return expected failures (`false`, `std::optional`, a reason) and throw only for broken invariants and failed setup. Catch only where you can recover or report. No exception may leave a thread, a C callback, or a JNI function. Check outside data where it enters: it must never crash the app or destroy what the user stored. Only `ui/`, `shell/`, and `hosts/` choose user-facing words.
- **Determinism:** no wall clock, global randomness, or global audio device in `core/`, `app/`, or `adapters/engine_*`: inject `IClock`, `IRng`, and `IAudioSource`. The one exception is libprojectM's `rand()`, which `ProjectMEngine` seeds. Behavior follows time, never the number of frames, and never the order of an unordered container.
- **Render loop:** add no wait for a file, the audio thread, or the GPU. Load and save on another thread, like `SettingsKeeper`. Reuse buffers instead of allocating per frame. The hidden overlay costs nothing, and the layout is computed only when the state changes.
- **Audio callbacks:** no locks, waits, logging, or file access, and no allocation for a normal block. Push into `core::AudioRingBuffer`, which takes one producer and one consumer.
- **Optimizations:** put the numbers before and after in the PR. `llvmpipe` timings say nothing about a real GPU.

## Tests and checks

- Test every behavior change: normal case, limits, and failures. Start a bug fix with a test that fails without it. New `./x` commands and scripts get tests in `tests/tools/`.
- Test through public interfaces, with fixed seeds and injected time. Only a test of a real thread may wait, polling with a deadline.
- Never weaken, skip, or delete a test to make it pass. Rewrite golden images (`SPECTRAE_UPDATE_GOLDENS=1`) only for an intended change, and look at them.

Build and run checks only through `./x`, which queues builds across worktrees (`./x --help` lists all commands). Full logs and JSON are in `out/`. While iterating, run targeted checks, such as `./x test --filter <pattern>`. `test`, `gallery`, `react`, `framerate`, and `triage` do not rebuild changed code: run `./x build` first, with the same `--preset`.

Run `./x setup` once per clone, and again when `tools/githooks/` changes. It installs the git hooks and the pinned `clang-format`. `./x doctor` finds missing tools.

Before opening a PR, read the full diff, run `deslop`, leave no new compiler warnings, and run once:

- **Always:** `./x check`, the full local gate. For docs or `site/` alone, `python3 -m unittest discover -s tests/tools -p "test_*.py"` is enough.
- **C++ that Android builds, or `hosts/android/`:** `./x android`.
- **`hosts/android/`, `adapters/audio_android/`, JNI, or a GPU backend:** the `needs-hw` label and `./x hw phone` (phone unlocked, music playing).
- **Threads or the ring buffer:** `setarch -R ./x build --preset linux-tsan`, then `setarch -R ./x test --preset linux-tsan`. Memory or parsing: the same with `linux-asan`, without `setarch -R`.
- **Engine steps or pacing:** `./x framerate` (minutes).
- **Visible UI changes:** `./x screenshots` (minutes). Look at each picture before committing it.

After a review fix or a conflict resolution, rerun only the affected commands. After a clean rebase, rely on CI. In the PR, list the checks you ran and skipped, and what nobody verified, such as a real device.

## Reviews

- A `code-review` is required for code PRs over 500 additions plus deletions (without generated files, fixtures, and `third_party/`), for any change to threads, the ring buffer, JNI, or stored user data (settings, likes, hidden and imported visuals), and when the issue or the user asks. Otherwise, read your own full diff.
- The reviewer is a different model from the author, from another provider when possible, at least at the tier the change needed.
- Use a new reviewer for each PR and send re-checks to the same one, unless it is unavailable.
- Fix or answer every finding. After substantial fixes, one re-check is mandatory: send the findings and the diff of the fixes. Repeat it only while a serious finding is open. Check minor fixes yourself.

## Skills

Read `.agents/skills/<skill>/SKILL.md` before the task it covers. Skills are pinned in [`skills-lock.json`](skills-lock.json) from [Bert0ns/agent-skills](https://github.com/Bert0ns/agent-skills): update them with `npx skills update -p`, never edit them here.

| Skill | Use it for |
|---|---|
| `using-agent-skills` | Finding the skill for a task |
| `idea-refine`, `grilling` | Shaping a vague idea; stress-testing a design decision |
| `ponytail` | Keeping a change small |
| `tdd` | Features and fixes, test first, on public interfaces |
| `deslop` | Cleaning the diff before a PR |
| `code-review` | Reviewing a branch against this file, its issue, and the specs |
| `unslop` | Its writing rules, for docs, issues, commits, and PRs |

- Only when the user asks: `caveman` (brief replies), `grill-me` (starts `grilling`), `ui-council` (UI review by two models), `system-design-docs` (architecture docs), `distributed-code-audit` (whole-repo audit), `improve-codebase-architecture` (refactoring ideas), `thermo-nuclear-code-quality-review` (very strict review).
- Compare with `origin/master`. Skip `/setup-matt-pocock-skills`, `GLOSSARY.md`, and skills that are not installed.

## Model routing

| Tier | Models | Use for |
|---|---|---|
| Light | Haiku 5.5 high, Codex Luna high | Mechanical edits, formatting, build script tweaks, trivial fixes, quick lookups |
| Workers | Sonnet 5.6 high, Gemini 4 Helium high (simpler tasks), Codex Terra | Most features and fixes, audio and preset adapters, UI scenes, tests, docs, edits to `docs/design.md` |
| Senior | Opus 5.6 low, Gemini 4 Neon low, Codex Sol 6.2 medium, Codex Astra 6.3 low | Features across modules, tricky UI or controller logic, unclear bugs, non-trivial reviews, orchestration |
| Strong | Opus 5.6 medium (moderate logic, real devices) or high (hardest), Gemini 4 Neon medium or high (also for the hardest), Codex Sol 6.2 high, Codex Astra 6.3 medium | Engine isolation, adaptive resolution, threads and the ring buffer, GL/GLES, JNI capture, new design decisions, performance, intermittent bugs |

- If a model is out of quota, use another in the same tier. If it gets a task wrong, move the task up a tier. If a Strong model fails, ask the user.

## Commits and pull requests

- Commit subjects and PR titles use `type(scope): subject`: at most 72 characters, imperative, starting with a lowercase verb, no final period, `!` before `:` for breaking changes. `commit-format` checks every commit in a PR.
- Types: `feat`, `fix`, `docs`, `test`, `refactor`, `perf`, `build`, `ci`, `chore`. Scopes: `core`, `ports`, `app`, `engine`, `audio`, `render`, `ui`, `shell`, `desktop`, `android`, `triage`, `tools`, `skills` (omit for a repo-wide change).
- The hooks check each commit: never skip them with `--no-verify`. They do not see the PR title: run `./x commits --title="<title>"` before opening the PR.
- In the body, explain why and cite the issue.
- Never credit an AI agent in commits or PRs: no `Co-Authored-By` line for a model and no "Generated with" line, even if your tool adds them.

## Layout

- `core/` (pure domain), `ports/` (interfaces), `app/` (use cases), `adapters/` (backends), `ui/` (state, layout, texts, gallery scenes), `shell/` (what both hosts share: the controller, the keepers, the GL overlay), `hosts/` (composition roots). See the module table in `docs/design.md`.
- `tools/`: offline CLIs, asset scripts, and `xlib/`, the code behind `./x`. `tests/`: `unit/`, `contract/`, `golden/`, `tools/`.
- `site/`: the website. Its contact form posts to a backend in another repository ([ADR-0008](docs/adr/0008-contact-form-shared-backend.md)).
- Releases: [`docs/releasing.md`](docs/releasing.md). Play listing: [`docs/play/`](docs/play/README.md).
