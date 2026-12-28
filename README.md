<p align="center">
  <img src="docs/images/icon.svg" width="96" height="96" alt="Spectrae icon: a white ghost with an equalizer for a face">
</p>

<h1 align="center">Spectrae</h1>

<p align="center">A full-screen music visualizer that reacts to whatever your device is playing, on Android, Windows, and Linux.</p>

<p align="center"><a href="https://github.com/Bert0ns/spectrae/releases/latest"><strong>Download the latest release</strong></a> or visit the <a href="https://bert0ns.github.io/spectrae/">website</a></p>

<p align="center">
  <img src="docs/images/desktop-controls.jpg" width="76%" alt="Windows: a pink and blue visual with the control bar along the bottom, music buttons included">
  <img src="docs/images/phone-controls.jpg" width="19%" alt="Android phone: an orange and black visual with the control panel and its Music row at the bottom">
</p>

<p align="center">
  <img src="docs/images/desktop-library.jpg" width="76%" alt="Desktop: the library of visuals in a side panel, with thumbnails">
  <img src="docs/images/phone-library.jpg" width="19%" alt="Android phone: the library in a drawer over the lower part of the screen, with the visual still in view above it">
</p>

## What it does

- Plays MilkDrop (`.milk`) visuals through [projectM](https://github.com/projectM-visualizer/projectm) and changes them by itself, every 10 seconds to 5 minutes.
- Lets you like a visual so it comes up more often, stay on it, or never see it again.
- Controls your music player too: previous song, play or pause, and next song, on Android phones and Windows (not Linux).
- Groups visuals by how much they move: Calm, Flow, and Wild.
- Shows the visuals as thumbnails in a library, and imports your own `.milk` files or `.zip` archives.
- Can skip visuals measured as fast-flashing, and lets you turn the bass reaction up or down.
- Works with touch on phones and foldables, and with mouse and keyboard on desktop.

**Flashing images:** some visuals flash quickly and may trigger seizures in people with photosensitive epilepsy. The skip option leaves out most fast, strobing ones. It does not make the app safe.

## Install

Get the file for your platform from the [latest release](https://github.com/Bert0ns/spectrae/releases/latest). `<version>` is the release number. `SHA256SUMS.txt` holds the checksums.

### Android

File: `spectrae-<version>-android-arm64-v8a.apk`

Needs Android 9 or newer on a 64-bit ARM device.

1. Open the APK on the phone. Android asks you to allow installs from the app you opened it with (your browser or file manager).
2. Play Protect may warn about an app it does not know, because Spectrae is not from an app store.
3. Start Spectrae and tap **Allow and start**, then allow microphone access.

**Updates through Obtainium:** the free [Obtainium](https://obtainium.imranr.dev/) app can install Spectrae from the GitHub releases and tell you about new versions. Install Obtainium first, then tap this button on the phone and add Spectrae.

<a href="https://apps.obtainium.imranr.dev/redirect?r=obtainium%3A%2F%2Fadd%2Fhttps%3A%2F%2Fgithub.com%2FBert0ns%2Fspectrae"><img src="site/images/badge-obtainium.png" width="161" height="48" alt="Get it on Obtainium"></a>

**How it hears the music:** Android calls the permission "microphone", but by default Spectrae reads the sound your phone is playing, not the room. It has no internet permission. Under **Listening to** in the settings you can pick the real microphone or a demo beat.

**Fire TV is not verified.** The APK has a TV layout but has not been tested on a Fire TV, and it does not install on 32-bit Fire OS.

### Windows

File: `spectrae-<version>-windows-x64.zip`

Needs 64-bit Windows 10 or newer and an OpenGL 3.3 graphics driver.

Unzip the whole folder and run `spectrae_desktop.exe`. The program is not code-signed, so Windows SmartScreen may show "Windows protected your PC". Choose **More info**, then **Run anyway**.

**How it hears the music:** it records what goes to your default output (WASAPI loopback). No permission or setup is needed.

**As a screensaver:** right-click `Spectrae.scr` in the unzipped folder and choose **Install**. Leave it in that folder, since it loads `projectM-4.dll` and the presets from beside itself. The first key, click, or mouse movement closes it, and **Settings** in Screen Saver Settings opens the app in a window, whose settings the screensaver uses.

### Linux

File: `spectrae-<version>-linux-x86_64.tar.gz`

Needs glibc 2.39 or newer (for example Ubuntu 24.04), OpenGL ES 3.0, and PulseAudio or PipeWire (`libpulse-simple`).

```bash
tar -xzf spectrae-<version>-linux-x86_64.tar.gz
cd spectrae-<version>-linux-x86_64
./spectrae_desktop
```

**How it hears the music:** it records the monitor of your audio output through PulseAudio or PipeWire. No permission or setup is needed.

**As a screensaver:** Linux desktops share no screensaver API, so start `./spectrae_desktop --screensaver` from an idle daemon. It runs full screen without controls, and the first key, click, or mouse movement closes it. For example, with `swayidle` on Sway or another wlroots compositor:

```bash
swayidle timeout 600 '/path/to/spectrae_desktop --screensaver'
```

`hypridle` takes the same command as an `on-timeout`, and `xidlehook --timer 600 '/path/to/spectrae_desktop --screensaver' ''` works on X11. Put your screen locker on a later timeout: Spectrae does not lock the session.

On Windows and Linux, press `H` for the controls, `D` for the library, `S` for settings, the left and right arrow keys to change visual, `F` for full screen, and `Q` to quit. If audio capture fails, the visuals follow a built-in demo beat instead. There is no on-screen warning: **Listening to** in the settings reads `(using demo beat)`.

## Build from source

These steps are for Ubuntu 24.04. They build the desktop app.

```bash
sudo apt-get install -y git python3 cmake g++ ninja-build pkg-config \
  libegl1-mesa-dev libgles2-mesa-dev libpulse-dev \
  libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev libxfixes-dev libxss-dev libxtst-dev \
  libwayland-dev libxkbcommon-dev libdecor-0-dev

git clone --recursive https://github.com/Bert0ns/spectrae.git
cd spectrae
./x doctor   # check the tools and print fixes for missing ones
./x build
./build/linux-debug/hosts/desktop/spectrae_desktop \
  --manifest hosts/android/app/src/main/assets/presets/manifest.json \
  --prefs build/preferences.json
```

`./x check` runs the gate every pull request has to pass. `./x android` builds the APK and needs the Android SDK and NDK.

## Documentation

- [Design document](docs/design.md): architecture, platforms, verification, and milestones.
- [UI specification](docs/ui/spec.md): screens and behavior.
- [Releasing](docs/releasing.md): tagged releases and package contents.
- [Privacy policy](https://bert0ns.github.io/spectrae/privacy/): what the app reads, stores, and sends.
- [Contact](https://bert0ns.github.io/spectrae/contact/): write to the maintainer privately, or [open a GitHub issue](https://github.com/Bert0ns/spectrae/issues).
- [Architecture decision records](docs/adr/).
- [Agent guidelines](AGENTS.md): AI coding agents write most of this repository, following these rules.

## License

Copyright (C) 2026 Davide Bertoni. Spectrae is licensed under the [GNU Affero General Public License v3.0 only](LICENSE) (`AGPL-3.0-only`).

Third-party code, fonts, and the community's MilkDrop presets and textures keep their own terms; see [`NOTICE.txt`](hosts/android/app/src/main/assets/licenses/NOTICE.txt). The “Get it on Obtainium” badge is from [Obtainium](https://github.com/ImranR98/Obtainium) (GPL-3.0), with its transparent padding trimmed.
