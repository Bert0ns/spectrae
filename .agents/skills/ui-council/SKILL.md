---
name: ui-council
description: "Run an independent UI/UX review of an application (web, mobile, or desktop) by a council of two models from different providers working on rendered UI screenshots and source code, then verify and merge their reports into one with scores, consensus issues, and maintainer decisions. Use only when the user explicitly asks for a UI council, a multi-model or two-model UI/UX review, or to compare the UI against an earlier council run."
---

# UI/UX Council

Two models from **different providers** review an application's UI and UX independently from the same brief. The orchestrator verifies their claims against code and screenshots, merges the reports into a single consensus document, and brings concrete decisions to the maintainer. The goal is a **simpler and more intuitive** product, not a more complex or detailed one.

Rather than relying on ad-hoc manual clicking or live personal devices, the council works from a **UI gallery**: rendered screenshots of every key screen and state (across relevant themes, locales, font scales, and viewports/form factors), paired with the source code for what static images cannot show (gestures, keyboard navigation, timing, animations, and screen readers).

**Keep the members unbiased.** Nothing they read mentions an earlier run or its scores: not the brief, not the launch message, not the council folder, and nothing left in `/tmp`. Historical comparison is strictly the orchestrator's job.

## Steps

### 1. Capture or render the UI gallery

Generate or capture PNGs of every key screen and state into an isolated gallery folder (for example, `/tmp/<project>-ui-gallery-<run>/`, where `<run>` is a version, release, or date):

- **Android / Compose:** UI gallery or screenshot tests (e.g., Paparazzi, Roborazzi, Compose preview tests).
- **iOS / SwiftUI:** Snapshot tests (`swift-snapshot-testing`, `XCUITest` captures).
- **Web / Desktop:** Playwright, Cypress, or Storybook screenshot capture across desktop and mobile viewports.
- **React Native / Expo:** Maestro, Detox, or Storybook screenshot suites.

Include an `index.md` describing each image, the naming convention (e.g., `screen-state_lang_theme_viewport.png`), and any rendering caveats that differ from production so reviewers do not flag test-harness artifacts as app bugs.

Spot-check a sample across key variants (primary locale, dark/light theme, scaled fonts, narrow and wide viewports). Any state without a screenshot is invisible to the council, so add the missing scene or capture first in its own PR before running the review.

### 2. Document the user flows

Before creating the new council folder, move or delete any earlier `/tmp/<project>-ui-council-*` folders so members cannot discover prior runs or scores.

Create `/tmp/<project>-ui-council-<run>/` and write `flows.md` from the codebase (or delegate this to a helper agent while the gallery renders).

For each primary user journey, list:
- the screens or views in order;
- the exact interactions (taps, clicks, keystrokes) required at each step, **counted directly from the code**;
- what each step displays and where errors, loading states, or exits occur.

Cover the core journeys: onboarding or first run, primary happy path, destructive or reversible actions, settings and preferences, and any long-running or background states.

### 3. Prepare the brief

Copy [`brief.md`](brief.md) into the council folder and fill in all placeholders:
- product summary and relevant design or architecture docs;
- non-negotiable product principles;
- **decisions already taken** (from earlier council issues/reports and design docs);
- target devices, viewports, themes, and locales;
- gallery folder path, image count, commit SHA, minimum coverage floor, UI source code paths, and forbidden commands.

Remove the placeholder instructions comment before launching reviewers.

### 4. Launch the two council members

Run two reviewers **in parallel**, each in an isolated session or worktree at the commit under review (no edits to the repo; write access only to the council folder). Pick two strong models from **different providers** (e.g., Anthropic + Google, or OpenAI + Anthropic) at a comparable tier, because different model families have different blind spots. When a chosen model is unavailable or out of credits, pick a model of the same tier from another provider if possible.

Give each member a short launch message naming only the brief path and its own report file, using provider names (`<provider-a>.md` and `<provider-b>.md`, e.g., `claude.md` and `gemini.md`). Neither member should know about previous runs or read the other's report. If a member ends its turn before finishing its report, nudge it to complete it.

### 5. Verify and merge the reports

If an earlier run exists, read its merged report and save it in your own scratchpad, **not in `/tmp`**, where the members could find it.

Verify every **high-impact claim** against the source code and, for anything visible, against the actual gallery screenshot. Quote `file:line` and image filenames. Correct or discard claims that do not hold, and explain why.

Write `report.md` in the council folder with these sections:
1. **Scores**: one column per member (`<provider-a>`, `<provider-b>`), plus columns from the earlier run if one exists.
2. **What changed** (if an earlier run exists): what is fixed, still open, and newly introduced.
3. **A. Both found it**: consensus issues with proposed simplest change, impact, and effort.
4. **B. `<provider-a>` only** and **C. `<provider-b>` only**: one section per member.
5. **Discarded**: claims that are factually false, undo a decision already taken, reverse a recent intentional change (check `git log` and issues), or violate a product principle.
6. **Decisions for the maintainer**: anything touching design docs or product principles, phrased as short numbered questions.
7. **Suggested first batch**: small, low-risk items supported by both members (or verified by the orchestrator) that require no product decision.

### 6. Persist the report

`/tmp` does not survive restarts or machine switches. Persist `report.md` and the individual reports in a durable location, typically a tracking issue (e.g., `feat(ui): simplify the UI after the <run> UI/UX council review`) or a project docs folder. If the project has no established tracking convention, confirm with the maintainer before opening a public issue.

When posting to an issue:
- Put the score summary and short consensus in the issue body.
- Post `report.md` as the first comment, followed by each member's report in its own comment inside a `<details>` block (watch platform comment limits, e.g., 65,536 chars on GitHub).
- Strip local machine paths (e.g., `/home/<user>/...`, `/Users/<user>/...`) before posting publicly.

### 7. Present decisions to the maintainer

Reply to the maintainer with:
- the score table (with previous run comparison if available);
- the consensus issues (one line per issue);
- the numbered decisions.

**Do not start implementation work until the maintainer answers.**

### 8. Turn decisions into incremental work

Once the maintainer decides:
- Update the tracking issue body with three parts: the score summary, a final **"Decisions taken by the maintainer"** section, and an area-by-area checklist preserving the report's issue IDs (`U1`, `U2`, ...). The updated body overrides the raw report.
- Assign implementation to the model the maintainer picks (default: a strong one).
- Split large work into focused, reviewable PRs (one area per PR).
- Keep the UI gallery working in every PR, adding screenshots or scenes for new states and updating design docs and localizations as needed.
- Have the maintainer check a running build before merge.

### 9. Re-run and compare

After the changes merge, run the council again from step 1 using the **exact same heuristics** in `brief.md`, then close the tracking issue with the before/after comparison.

## Rules

- Council members only write their report in the council folder: no repo edits, commits, or pushes.
- Reviewers work from the gallery, `flows.md`, and source code. No live personal devices, simulators, or forbidden build/test commands.
- Reports reference gallery images by filename and never copy or embed raw image binaries.
- Keep the heuristics in `brief.md` fixed across runs so scores remain comparable over time.
