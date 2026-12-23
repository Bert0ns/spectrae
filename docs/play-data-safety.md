# Play Console: privacy answers

For the maintainer, to fill in the Play Console ([#74](https://github.com/Bert0ns/spectrae/issues/74)). It restates the [privacy policy](https://bert0ns.github.io/spectrae/privacy/) (`site/privacy/index.html`) for the current app. A change to what the app reads, stores, or sends changes both, and the form.

## Privacy policy

- URL, in the Play Console field and in the app (**Settings → About → Privacy policy**): `https://bert0ns.github.io/spectrae/privacy/`
- It names the app, Spectrae, and the developer, Davide Bertoni. The developer name on the store listing has to match.
- Contact: the website's [contact form](https://bert0ns.github.io/spectrae/contact/) or GitHub Issues. The form belongs to the website, not the app, so it changes no answer below.

## Data safety form

| Question | Answer |
|---|---|
| Does your app collect or share any of the required user data types? | **No** |

With `No`, the form asks nothing about data types, encryption in transit, or deletion requests, and the listing says that no data is collected or shared.

Why `No` is right, by Google's [definitions](https://support.google.com/googleplay/android-developer/answer/10787469?hl=en): to *collect* is to send data off the device, and data processed only on the device does not need to be declared.

- **Audio** (`Visualizer(0)` and the microphone) is processed in memory on the device. It is not stored or sent.
- **Settings, likes, hidden visuals, and imported files** stay in the app's private storage.
- **The network:** the merged manifest has no `INTERNET` permission, and the app has no SDKs that send data.
- **Other apps:** the music buttons send media keys, and the two links in About open the browser with a fixed address. Neither carries user data.
- **Export liked** writes a file where the user chooses, on their request.
- **Crash reports** that Android sends to Play are collected by Google, not by the app.

Account creation: the app has none, so no account deletion URL is needed.

## When these answers stop being true

Check the form again before a release that adds the `INTERNET` permission, any SDK (crash reporting and analytics included), any new permission, or anything that writes audio to a file.

## Release to publish

Upload a version newer than 0.3.0, which has no link to the policy in the app. Versions 0.1.0 and 0.2.0 also declare `FOREGROUND_SERVICE_MEDIA_PROJECTION` and `POST_NOTIFICATIONS`.
