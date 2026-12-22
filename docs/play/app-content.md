# Play Console: app content answers

Drafts for the **App content** page ([#74](https://github.com/Bert0ns/spectrae/issues/74)), for the app as it is on `master`. Privacy policy and Data safety are in [play-data-safety.md](../play-data-safety.md). The maintainer submits the forms; **Open** marks what only they can decide.

## Ads

**No, the app does not contain ads.** It has no ad SDK, no `INTERNET` permission, and promotes no other app.

## App access (sign-in details)

**All functionality is available without special access.** There are no accounts, sign-in, payments, or locked features.

Note for the reviewer, if the form offers a free text field:

> Tap "Allow and start" and allow the microphone permission, then play any music on the device. To see the visuals move without music or the permission, tap "Try it with a demo beat" on the first screen.

## Advertising ID

**No, the app does not use an advertising ID.** It has no SDK, and the manifest declares only `RECORD_AUDIO` and `MODIFY_AUDIO_SETTINGS`.

## Content rating (IARC questionnaire)

The questions are only visible in Play Console, so match these by topic. Choose the category for an app that is not a game or a social app (entertainment, or `All other app types`).

| Topic | Answer | Why |
|---|---|---|
| Violence, blood, frightening content | No | The visuals are abstract shapes and colors |
| Sexuality or nudity | No | As above |
| Profanity or crude humor | No | The app's text has none. Preset titles are the authors' own names, shown in the app; none is strong language |
| Drugs, alcohol, tobacco | No | Nothing depicts them. One preset title contains the word "pipeweed" |
| Gambling, real or simulated | No | None |
| Users can interact or share content with each other | No | Imported visuals stay on the device |
| Shares the user's location | No | No location permission |
| Digital purchases | No | None |
| Unrestricted internet access or web browser | No | Two fixed links (source code, privacy policy) open in the user's browser |

The expected result is the lowest rating. The questionnaire does not cover flashing images, so the warning stays in the description and on the app's first screen.

**Open:** the form asks for an email address for the rating authorities.

## Target audience and content

**Proposed: 13 to 15, 16 to 17, and 18 and over.** Not designed for children.

- Some visuals flash quickly, and the app cannot promise to leave every one of them out.
- It was not designed or tested for children. Choosing an age group under 13 brings in the [Families policy](https://support.google.com/googleplay/android-developer/answer/9893335).
- The preset titles were not written with children in mind.

If Play finds that the listing appeals to children (the logo is a friendly ghost), keep the age groups and change the graphics it names.

**Open:** the maintainer confirms the age groups. Choosing only 18 and over is the cautious alternative.

## Other declarations

| Declaration | Answer |
|---|---|
| News app | No |
| Government app | No |
| Financial features | None |
| Health features | None |
| Foreground service, high-risk permissions | None declared, so no extra form is expected |
