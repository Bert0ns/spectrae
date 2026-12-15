# UI/UX council brief: <project name>

<!-- The orchestrator fills in everything in angle brackets and deletes this comment before launching reviewers. -->

You are one of two independent reviewers of the application's UI and UX. The other reviewer is a different model. Do not look for its report, and do not read earlier council reports or issues about them. Your own independent judgment is the point.

## The goal

The goal is a **simpler and more intuitive** product, not a more complex or detailed one. Prefer removing, merging, renaming, or reordering. Any proposal that adds a screen, a setting, extra copy, or a new control must justify itself against that goal.

## The product

<1 to 3 sentence summary of what the app does and who uses it.>

Read `<design or architecture docs, e.g., README.md, docs/design.md>`.

These are product principles. Do not propose breaking them. If one hurts the UX, raise it as an open question:
- <principle 1>
- <principle 2>
- <principle 3>

The maintainer has also decided these. Treat them the same way:
- <decisions already taken, one per line, or "None yet.">

Target context: <primary devices/viewports, themes, font scales, and supported locales/languages>.

## What to look at

1. **The gallery** in `<gallery folder>`: `<count>` PNGs of the app at commit `<commit>`, captured from the real UI. `index.md` describes each image, and its notes at the top list any harness differences from production. Those differences are not app bugs. File names follow `<naming pattern, e.g., screen-state_lang_theme_viewport.png>`. Look at the images: at least every `<primary locale>` image on `<primary device/viewport>`, plus the variants of the main screens.
2. **The flows** in `<council folder>/flows.md`, with the step and interaction counts derived from the code.
3. **The code**: `<paths to UI components, screens, routing, styles, and localization/string files>`. Use the code for what static images cannot show (gestures, keyboard navigation, focus order, timing, animations, screen reader labels) and cite `file:line` for any claim about behavior.

## Your report

Write your report in `<language, e.g., English>` to `<council folder>/`, under the file name given in your launch message. Use plain words and no em dashes. Structure it with these exact sections:

1. **Overall score** (1 to 10), with two or three sentences explaining why.
2. **Scores per heuristic** (1 to 10), one or two sentences each, citing gallery filenames:
   - Simplicity
   - Visibility of system status
   - Match with the user's language and mental model
   - User control and freedom
   - Consistency and standards
   - Error prevention
   - Recognition rather than recall
   - Efficiency
   - Aesthetic and minimalist design
   - Accessibility: touch/click targets, font scale, contrast, keyboard/screen reader support, dark/light theme
   - Adaptivity: responsive layouts, viewports, and form factors
3. **Issues**, most important first, up to about 25. For each issue include:
   - an ID (`U1`, `U2`, ...) and a short title;
   - where it is: gallery filenames, and `file:line` when relevant;
   - the problem and its cost to the user;
   - the simplest change;
   - impact (`high`, `medium`, `low`) and effort (`small`, `medium`, `large`);
   - whether it touches a product principle or prior decision above.
4. **Keep**: what already works well and must survive a redesign.
5. **Open questions** for the maintainer.

## Rules

- Write only your report in the council folder. Do not edit repo files, commit, or push anything.
- Do not run live devices, simulators, or heavy build/test commands (`<forbidden commands/tools, e.g., adb, simctl, Gradle, full builds>`).
- Reference images by filename. Never copy image files into the report.
- When done, reply with your overall score and your top five issues, one line each.
