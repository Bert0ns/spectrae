# Spectrae UI specification

Approved on 2026-12-16. This is the target for the UI redesign tracked by [#64](https://github.com/Bert0ns/spectrae/issues/64). [`docs/design.md`](../design.md) describes what the code does today; each pull request that implements a part of this spec updates it.

The mockups in [`mockups/`](mockups/) show the intended look. Where a mockup and this text disagree, this text wins. The visuals in them are real frames of the bundled presets.

| | |
|---|---|
| ![Controls](mockups/phone-controls.jpg) | ![Mood](mockups/phone-mood.jpg) |

## Principles

1. **The visual is the product.** The app opens full screen with nothing on top. A hidden overlay costs no draw call and no upload.
2. **It runs by itself.** Most people put on music and do not touch the app again. Visuals change on their own, at a pace and mood the user picks.
3. **One panel, at the bottom.** Everything needed while watching is in one panel within thumb reach. Nothing sits at the top of the screen.
4. **Pictures, not names.** Preset names mean nothing to most people, so every choice between presets shows a thumbnail.
5. **No internals on the main screen.** Frame rate, render scale, capture backend, engine, and preset tier appear only in Settings.
6. **Nothing is lost by accident.** Hiding a preset can be undone.

## Words

Use these words in the UI. Do not use the internal names on screen.

| On screen | In code today | Meaning |
|---|---|---|
| Visual | preset | One MilkDrop preset or native scene |
| Stay / Stay on this visual | lock | Stop changing by itself |
| Like, Liked | favorite | Saved; also picked more often (`SchedulerConfig::favorite_weight`) |
| Never show this again, Hidden | ban | Excluded until restored |
| Library | preset drawer | All visuals |
| Mood: Calm, Flow, Wild | none | Group by measured motion |
| What plays next | none | The pool automatic changes pick from |

## Units

All sizes are dp. `Viewport::density_scale` converts them to pixels. TV sizes are dp at density 1.5, so a 1920x1080 screen is 1280x720 dp.

## Theme

| Token | Value | Use |
|---|---|---|
| `pane` | `rgba(12, 10, 15, 0.86)` | Panels and labels over the visual |
| `solid` | `#110F15` | Library, settings, sheets |
| `raised` | `rgba(255, 255, 255, 0.12)` | Buttons and chips on a panel |
| `line` | `rgba(255, 255, 255, 0.16)` | Dividers |
| `ink` | `#FFFFFF` | Text, icons, selected fill |
| `ink_secondary` | `rgba(255, 255, 255, 0.76)` | Second line of text |
| `ink_on_light` | `#110F15` | Text on a white fill |
| `accent` | `#FF7A1A` | Time to the next change, current visual, switches that are on, the main first-run button |
| `ink_on_accent` | `#170A00` | Text on `accent` |
| `accent_text` | `#FF9A4D` | "Undo" |

- Panels are flat. No blur, gradients, or shadows: they cost fill rate on Fire TV GPUs.
- Contrast is checked with `pane` composited over pure white, the worst case: at least 4.5:1 for all text.
- Selected means a white fill with `ink_on_light` text. Orange never means "selected", except for the outline of the visual that is playing and of the chosen mood.

### Type

Archivo (OFL-1.1), static instances at two widths. Do not load fonts from the network.

| Style | Size / line | Weight | Width | Use |
|---|---|---|---|---|
| `title` | 28 / 31 | 750 | 118% | Library, Settings |
| `sheet_title` | 24 / 28 | 750 | 118% | What plays next, No sound yet (22) |
| `section` | 19 / 23 | 700 | 112% | Settings sections |
| `name` | 20 / 24 | 650 | 100% | Visual name in the panel |
| `body` | 17 / 24 | 550 | 100% | Settings rows, paragraphs (400) |
| `label` | 16 / 20 | 600 | 100% | Buttons, chips |
| `secondary` | 15 / 20 | 400 | 100% | Author, second lines |
| `caption` | 14 / 19 | 400 | 100% | Author on library cards |

Nearest available static weight is fine (400, 600, 700). TV styles: name 40, author 22, buttons 22, row titles 24, card names 19. Long names get an ellipsis at the end and never wrap or overflow.

### Icons

[`assets/icons/ui/`](../../assets/icons/ui/): 18 icons, 24x24 view box, 2 dp white stroke, round caps. Tint them in code. The app logo is `assets/icons/spectrae_foreground.svg`.

## Form factors

Pick the first rule that matches. Sizes are in dp after removing display cutouts and system insets.

| Layout | When | Controls | Library, Settings | Mood, More |
|---|---|---|---|---|
| TV | `Viewport::is_tv` | TV panel | Full screen | Panel replaces the controls |
| Bar | Landscape and height < 600, or pointer input and width >= 840 | One row along the bottom | Right panel | Right panel, bottom aligned |
| Wide dock | Width >= 600 | Stacked panel, 452 wide, centered | Right panel | Right panel, bottom aligned |
| Dock | Otherwise | Stacked panel, full width minus 16 each side | Full screen | Bottom sheet |

- Right panel: width `min(440, width / 2)` (400 in the wide dock), 16 from the edges (12 in phone landscape), radius 26.
- While a right panel is open, the wide dock moves left to x = 16 if both fit without overlap. In every other case the controls are hidden until the sheet closes.
- Fold, unfold, rotation, and split screen switch layout live and keep the open sheet and its scroll position.

### Dock

![Foldable](mockups/foldable-controls.jpg)

Radius 30, `pane` fill, 20 from the bottom (28 in the wide dock), padding 18 top, 16 sides, 6 bottom.

1. Name and author on the left, Like (52) on the right.
2. Library (52), Previous (56), Stay (76), Next (56), More (52), spread evenly.
3. A 48 high full-width button: mood in bold, then `next in 13 s`, then a chevron. It opens the mood sheet.

### Bar

![Landscape](mockups/phone-landscape.jpg)

Radius 26, 14 from the edges (28 on desktop). Three columns `1fr auto 1fr`: name, author and Like; Previous (52), Stay (68), Next (52); mood button, Library (48), More (48), and on desktop Full screen (48). In phone landscape the mood button stacks its two texts.

### TV

![TV controls](mockups/tv-controls.jpg)

- Everything stays inside the 5% safe area: 64 left and right, 36 top and bottom.
- Controls: name (40) and author on the left, ring and `Calm next in 14 s` on the right, then one row of 68 high labeled buttons: Back, Next, Stay, Like, Library, Mood, Settings. First focus is Next.
- Focus is a white fill with dark text. On a library card it is a 5 dp white outline and a 1.06 scale. Focus never depends on color alone.
- Library: the focused visual fills the top 300 dp with its name on a `pane` label. Below, one row per group in this order: Liked (if any), Calm, Flow, Wild. Cards are 226x127, 20 apart. Left and Right move in a row, Up and Down move between rows and scroll.

![TV library](mockups/tv-library.jpg)

## Behavior

### Overlay

- Hidden at start. Shown by a tap, a click, `Space`/`Tab`, or OK on a remote.
- Hides after 5 seconds without input (setting later, see #47). Any input on the overlay restarts the timer. An open sheet pauses it.
- There is no pin. A tap on the visual hides the overlay at once.
- Changing the visual by swipe, arrow, or by itself never shows a hidden overlay.
- Back order: sheet, then controls, then leave the app. Closing a sheet shows the controls.
- Motion: 220 ms ease-out, 18 dp upward slide with a fade. None of it when the system asks for reduced motion.

![Full screen](mockups/phone-fullscreen.jpg)

### Input with the controls hidden

| Action | Touch | Keyboard | Remote |
|---|---|---|---|
| Next, previous | Swipe left, right | `Right`/`N`, `Left`/`P` | Right, Left |
| Like | Double tap (never removes a like) | `V` or `Up` | Up |
| Library | Swipe up | `D` or `Down` | Down |
| Show controls | Tap | `Space`/`Tab`/`H` | OK |
| Stay | none | `L` | none |
| Leave | Back | `Esc` | Back |

With the controls shown, arrows on a remote move the focus instead. Other keys: `B` hides the visual, `M` opens the mood sheet, `S` opens Settings, `E` switches style, `F`/`F11` full screen, `Q` quits. `I` (pin) is removed.

Touch thresholds keep the current values (tap slop 24 dp, swipe at least 64 dp and 1.5 times the other axis). A second tap within 260 ms and 48 dp is a double tap, so a single tap acts after 260 ms, and only on the visual itself: buttons react at once.

### Changing by itself

- Every 20 seconds by default; choices are 10 s, 20 s, 1 min, 5 min.
- The orange ring around Stay fills from 0 to 100% over that time. The text counts down in whole seconds, or minutes above 90 s.
- Stay on: the ring button turns white with a closed lock, and the text reads `staying on this one`. Next and Previous still work and Stay remains on.
- Any change of visual restarts the timer. An open sheet pauses it.

### What plays next

![Mood](mockups/phone-mood.jpg)

Five pools: Calm, Flow, Wild, Everything (default), Liked.

| Mood | `avg_motion` from triage | In the current pack of 32 |
|---|---|---|
| Calm | < 0.020 | 9 |
| Flow | 0.020 to < 0.045, or unknown | 16 |
| Wild | >= 0.045 | 7 |

- Picking a pool takes effect at once: if the current visual is not in it, change to one that is. The sheet stays open.
- Picking an empty pool changes nothing and shows `Like a few visuals first`.
- Picking a visual in the library plays it even when it is outside the pool; the next automatic change goes back to the pool.

### Library

![Library](mockups/phone-library.jpg)

- Chips: All, Liked, Calm, Flow, Wild, each with its count. They filter the grid and do not change the pool.
- Two columns of 16:9 cards (radius 14): thumbnail, name, author, and a heart badge when liked. The visual that is playing has a 3 dp orange outline.
- A tap plays the visual, closes the library, and shows the controls.
- Hidden visuals are not listed. A visual without a thumbnail shows its name on `raised`.
- Empty Liked: `Nothing liked yet. Double-tap a visual while it plays and it shows up here.` On TV: `Press Up while a visual plays and it shows up here.`

### More

`Never show this again` (`You can bring it back from Settings`), `Settings` (`Sound, pace, your presets`), `Close`.

### Messages

One at a time, centered above the controls, `pane` fill, radius 26, 52 high.

| Message | When | Time |
|---|---|---|
| `Liked. It will come up more often` | Like added; also a large heart for 700 ms | 2.2 s |
| `Removed from Liked` | Like removed | 2.2 s |
| `Hidden` + `Undo` | After Never show this again | 6 s |
| `Like a few visuals first` | Empty pool picked | 2.2 s |
| `Tap for controls, swipe to change` | Once, after first run | 2.2 s |

Opening a sheet clears the message. Undo restores the visual and goes back to it. With **Keep the screen clean** on, no message or heart appears while the controls are hidden, and "No sound yet" does not open by itself.

### No sound

![No sound](mockups/phone-no-sound.jpg)

Opens once when no signal arrived for 10 seconds after start, over the visual. `No sound yet`, `Play something in Spotify or any other app. The visuals join in by themselves.` Buttons `Use microphone` and `Got it`. It closes by itself when sound arrives. On desktop and TV the text is the same, without `Use microphone` on TV.

### First run

![First run](mockups/phone-first-run.jpg)

One screen, before any visual moves, that covers both the audio permission (#69) and the flashing warning (#71):

- The background is a still image or `solid`, never a running preset.
- Title `Let the visuals hear your music`. Text `Your phone will ask for microphone access. That is how Android lets Spectrae follow what's playing. Sound stays on this phone.`
- Warning: `Some visuals flash quickly and may trigger seizures in people with photosensitive epilepsy.` It is `ink`, at least `body` size, and above the buttons. The mockup shows a shorter line; this text replaces it.
- `Allow and start` accepts the warning and then shows the system dialog. `Try it with a demo beat` accepts the warning and starts on the synthetic click track without asking.
- Denied: start anyway, then show `No sound yet`.
- Platforms without a permission show the warning with one `Start` button. Selftests and headless runs never show this screen.

### TV start

![TV start](mockups/tv-start.jpg)

For 8 seconds after each start, or until the first key: a drawing of the remote's keys, `Put some music on and sit back`, `Visuals change on their own. OK shows the controls, Back hides them.`

### Settings

![Settings](mockups/phone-settings.jpg)

| Section | Row | Control | Default |
|---|---|---|---|
| Sound | Listening to | Change: this device, microphone (desktop: output device) | This device |
| | Reaction to bass | Slider 0 to 200%, step 10 | 100% |
| Playback | What plays next | Change: opens the mood sheet | Everything, every 20 s |
| | Skip flashing visuals | Switch | Off |
| | Keep the screen clean | Switch | Off |
| | Style | Switch: MilkDrop, Spectrum bars | MilkDrop |
| Your presets | Add presets | `.milk` files or a `.zip` | |
| | Export liked | One `.zip` | |
| | Hidden visuals | Restore all, with a count | |
| Advanced | Performance readout | Switch: `120 fps, scale 1.00, system sound` at the top left | Off |
| | About | Opens About (#70) | |

Changes apply at once and survive a restart.

## Desktop

![Desktop](mockups/desktop-controls.jpg)

Same as the bar layout, plus: hover lightens a button to `rgba(255, 255, 255, 0.2)`, a tooltip after 500 ms gives the name and the key, the wheel scrolls open lists, and the cursor hides with the overlay in full screen.

## Quality gates

- `./x gallery` covers phone portrait, phone landscape, foldable, desktop, and TV with zero violations: no text overflow, contrast, touch targets of at least 48 dp, focus reachability, TV safe area.
- Every control has an accessible label in the widget model, even when it shows only an icon.
- Showing or updating the overlay never drops a frame on the reference phone (Samsung SM-F966B).

## Rejected alternatives

- **Press and slide** (four actions around the finger): fast once learned, but nobody discovers it and the finger covers the visual.
- **Filmstrip** (thumbnails in the main panel): turns a lean-back app into a browser and needs many textures in the panel.
