# Google Play listing

What to paste and upload into the Play Console for `io.github.bert0ns.spectrae` ([#74](https://github.com/Bert0ns/spectrae/issues/74)). Phones only: Fire TV is unverified, so do not add the Android TV form factor, even though the manifest has a TV launcher entry.

| File | Play Console field |
|---|---|
| [`listing/en-US/title.txt`](listing/en-US/title.txt) | App name (30 characters) |
| [`listing/en-US/short-description.txt`](listing/en-US/short-description.txt) | Short description (80) |
| [`listing/en-US/full-description.txt`](listing/en-US/full-description.txt) | Full description (4,000) |
| [`graphics/icon.png`](graphics/icon.png) | App icon, 512x512 32-bit PNG |
| [`graphics/feature-graphic.jpg`](graphics/feature-graphic.jpg) | Feature graphic, 1024x500 |
| `graphics/phone-*.jpg` | Phone screenshots, in file name order |
| [`app-content.md`](app-content.md) | Ads, app access, content rating, target audience, other declarations |
| [`../play-data-safety.md`](../play-data-safety.md) | Privacy policy and Data safety |
| [`tester-guide.md`](tester-guide.md) | For closed testers |

`tests/tools/test_play_listing.py` checks the text limits and image sizes.

Limits and rules were read on 2026-12-22 from Play's [preview assets](https://support.google.com/googleplay/android-developer/answer/9866151), [store listing fields](https://support.google.com/googleplay/android-developer/answer/9859152), [metadata policy](https://support.google.com/googleplay/android-developer/answer/9898842), and [icon specifications](https://developer.android.com/distribute/google-play/resources/icon-design-specifications). Check them again before a later submission.

## Images and alt text

Play asks for alt text of at most 140 characters with each graphic.

| Image | Visual shown | Alt text |
|---|---|---|
| `icon.png` | None: the app's logo (`assets/icons/spectrae_foreground.svg`) | |
| `feature-graphic.jpg` | Spectrum bars | Spectrae, music visualizer, over colored spectrum bars |
| `phone-1-visual.jpg` | Spectrum bars | Colored spectrum bars filling the screen |
| `phone-2-controls.jpg` | Spectrum bars | Controls over the visual: like, library, previous, stay, next, more, and music buttons |
| `phone-3-first-run.jpg` | None: first-run screen | First start: why Android asks for the microphone, a flashing warning, and Skip flashing visuals |
| `phone-4-sound-source.jpg` | Spectrum bars | Listening to: this device, microphone, or demo beat |
| `phone-5-settings.jpg` | None: Settings | Settings for sound, reaction to bass, playback, and your own visuals |
| `phone-6-landscape.jpg` | Spectrum bars | Landscape: controls in one row along the bottom |

**Only Spectrae's own visual appears.** No community preset has a confirmed license ([ADR-0007](../adr/0007-community-presets-without-confirmed-license.md)), and publishing a listing gives Google a license to use its images for promotion, which Spectrae cannot give for them. That is why there is no screenshot of the library or of What plays next: both show preset thumbnails.

**How they were made:** not device captures. A temporary headless renderer, not committed (as for the README screenshots), drove the `DesktopController`, `GlOverlayRenderer`, and engines of the Android host in touch mode on Mesa, with the bundled pack loaded, synthetic music fed as `Visualizer(0)` blocks, and a music control that reports music playing. Portrait is 1080x1920 at density 2.625, landscape 1920x1080 at density 2. Render them again when the UI, the pack size, or the logo changes.

## Left to the account owner

Before the first upload:

- **Contact email.** Play shows it publicly and requires it. None is chosen, and none goes in this repository.
- **Version.** Upload a version newer than 0.3.0, which has no privacy policy link in the app ([release to publish](../play-data-safety.md#release-to-publish)).
- **App signing key.** Decide it before the first rollout to open testing or production ([which key signs what](../releasing.md#which-key-signs-what)).
- **Developer name:** it has to match the privacy policy.
- **Category:** suggested `Music & Audio`, as an app (not a game), free.
- **Website:** `https://bert0ns.github.io/spectrae/`.
- **Title:** the app's own name is `Spectrae`; the proposed store title adds `Music Visualizer`.
- **Testers:** personal developer accounts created after 13 November 2023 need [12 testers opted in for 14 days in a row](https://support.google.com/googleplay/android-developer/answer/14151465) before production. Create the list or Google Group and put the links in the [tester guide](tester-guide.md).

Confirm on a phone before submitting, and delete the line from the full description if it fails:

- `Sends previous, play or pause, and next to your music player` (not tried with a player on a device when it was added).
- `Adds your own .milk files or .zip archives, and exports the ones you like` (the Android file pickers).

The description does not mention TalkBack: the app supports it, but it has not been tried with TalkBack on a phone. Add it once it has.
