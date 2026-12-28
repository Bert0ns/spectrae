# ADR-0010: Italian and English texts side by side in one header

- **Status:** Accepted
- **Date:** 2026-12-24
- **Issue:** [#209](https://github.com/Bert0ns/spectrae/issues/209)

## Context

The app is shown in English and Italian on Android, Windows, and Linux. The UI is drawn by our own C++ code, about 150 short texts, and the same code runs headless in the gallery and the tests. A missing or broken translation should never reach a user, and no agent or translator tool runs outside `./x`.

## Decision

1. **Every text is a `ui::Phrase{"English", "Italian"}` in `ui/include/ui/words.hpp`.** Its constructor is `consteval`: an empty text, different placeholders in the two languages, or a character that the fonts lack does not compile. A `CountedPhrase` holds the form for one and for any other number.
2. **A text is a whole sentence with numbered placeholders** (`{0}`), never glued from pieces, because the word order and agreement differ.
3. **The language is state:** `UiState::language`, English by default. The host reads the system's first preferred language (`SDL_GetPreferredLocales`) at start and again on `SDL_EVENT_LOCALE_CHANGED`, and hands it to `Controller::set_language()`. Any Italian gives Italian, anything else English. There is no setting.
4. **`core/`, `app/`, and `adapters/` know no language.** They return results and reasons; `ui/`, `shell/`, and `hosts/` choose the words. Widget ids, settings, logs, command-line output, and reports stay the same in every language.
5. **The few texts Android itself shows** (the shortcuts and one toast) are string resources, in `res/values` and `res/values-it`.

## Alternatives

- **gettext, ICU, or Fluent:** a dependency, catalogs to ship on every platform, and missing translations found only at run time.
- **Android string resources for everything:** does not reach the desktop, the gallery, or the tests.
- **A JSON file per language:** the two texts end up apart, and errors show up only when it is loaded.

## Consequences

- A third language is a third argument in every phrase, and the compiler lists what is missing. A language with more plural forms than two, or outside the fonts' Latin letters, needs more than that.
- Where the system reports no change while the app runs (Linux), a new language applies at the next start.
