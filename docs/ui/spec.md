# Spectrae UI specification

Approved on 2026-12-16 and revised the same day after an independent review. The redesign it describes ([#64](https://github.com/Bert0ns/spectrae/issues/64)) shipped in December 2026. [`docs/design.md`](../design.md) describes what the code does; a change to the UI updates both.

The pictures in [`mockups/`](mockups/) show the app itself, drawn by `./x screenshots` over real frames of the bundled presets. Where a picture and this text disagree, this text wins.

| | |
|---|---|
| ![Controls](mockups/phone-controls.jpg) | ![Mood](mockups/phone-mood.jpg) |

## Principles

1. **The visual is the product.** The app opens full screen with nothing on top. A hidden overlay costs no draw call and no upload.
2. **It runs by itself.** Most people put on music and do not touch the app again. Visuals change on their own, at a pace and mood the user picks.
3. **One panel, at the bottom.** Everything needed while watching is in one panel within thumb reach. Nothing sits at the top of the screen.
4. **Pictures, not names.** Preset names mean nothing to most people, so every choice between visuals shows a thumbnail.
5. **No internals on the main screen.** Frame rate, render scale, capture backend, engine, and preset tier appear only in Settings.
6. **Nothing is lost by accident.** Hiding a visual can be undone.

## Words

Use these words in the UI. Do not use the internal names on screen.

| On screen | In Italian | In code today | Meaning |
|---|---|---|---|
| Visual | Visual (masculine, the same in the plural) | preset | One MilkDrop preset or native scene |
| Stay / Stay on this visual, Staying | Resta / Resta su questo visual, Fermo | lock | Stop changing by itself |
| Like, Liked | Mi piace | favorite | Saved; also picked more often (`SchedulerConfig::favorite_weight`) |
| Never show this preset again, Hidden | Non mostrare più questo visual, Nascosti | ban | Excluded until restored. The one English text that says preset, as the maintainer chose |
| Library | Libreria | preset drawer | All visuals |
| Mood: Calm, Flow, Wild | Ritmo: Calmi, Fluidi, Scatenati | `Mood` | Group by measured motion |
| What plays next | Prossimi visual | `PlaybackPool` | The pool automatic changes pick from |
| Music, song | Musica, brano | `IMediaControl` | What another app is playing, never a visual |

### Languages

The app is in Italian when the system's first language is Italian, of any region, and in English otherwise. It has no setting for it. A new system language applies at once on Android and Windows, except to a message already on screen, and at the next start on Linux.

This document quotes the English texts. All texts are in [`ui/include/ui/words.hpp`](../../ui/include/ui/words.hpp), both languages side by side ([ADR-0010](../adr/0010-ui-language-in-the-source.md)). Rules for a new one:

- Write the whole sentence in both languages, with placeholders for names and numbers, and a singular and a plural where a number is shown.
- Italian is informal (tu), short, and has no English word where a common Italian one exists. It is about a quarter longer: shorten the words before the layout cuts them.
- Names of visuals and authors, license texts, logs, and command-line output are not translated.

## Units

All sizes are dp. `Viewport::density_scale` converts them to pixels. TV sizes are dp at density 1.5, so a 1920x1080 screen is 1280x720 dp.

## Theme

| Token | Value | Use |
|---|---|---|
| `pane` | `rgba(12, 10, 15, 0.86)` | Panels and labels over the visual |
| `solid` | `#110F15` | Library, settings, sheets |
| `raised` | `rgba(255, 255, 255, 0.12)` | Buttons and chips on a panel |
| `line` | `rgba(255, 255, 255, 0.16)` | Dividers |
| `ink` | `#FFFFFF` | Text, icons, focus fill |
| `ink_secondary` | `rgba(255, 255, 255, 0.76)` | Second line of text |
| `ink_on_light` | `#110F15` | Text on the focus fill |
| `ink_on_light_secondary` | `rgba(17, 15, 21, 0.76)` | Second line of text on the focus fill |
| `raised_on_light` | `rgba(17, 15, 21, 0.59)` | Switch and slider tracks on the focus fill |
| `accent` | `#FF7A1A` | What is selected or on, time to the next change, the main first-run button and `Allow` |
| `ink_on_accent` | `#170A00` | Text on `accent` |
| `accent_text` | `#FF9A4D` | "Undo" |

- Text and icons never sit directly on the visual. The performance readout, the heart badge on cards, mood names on pictures, and the `Flashes` label have a `pane` background. The large heart after a like has a `solid` outline instead.
- Panels are flat. No blur, gradients, or shadows: they cost fill rate on Fire TV GPUs.
- Contrast is checked with `pane` composited over pure white, the worst case: at least 4.5:1 for all text.

### Selected, on, and focused

Two marks, never mixed, so one control can carry both:

- **Selected or on is orange.** A 3 dp `accent` outline around chips, `Everything` and `Liked`, the pace parts, mood cards, the chosen source under `Listening to`, the playing visual, Like once liked, and Stay while on. A switch that is on has an `accent` track with the knob on the right. Full screen is not marked: it changes the window, its label already says which way, and the app opens full screen.
- **Focus is white.** With a keyboard, D-pad, or remote, the focused button, chip, or row fills white with `ink_on_light` content inside a white outline. Nothing else ever fills a button with white. A picture card (library, mood) keeps its picture and gets the outline only.
- A button that is focused and on is white with the orange outline. Neither mark relies on color alone: the outline and the fill are shapes, and Like, Stay, and switches also change their icon or knob.
- A focused switch or slider row grows 8 dp on each side, so its text does not touch the edge of the fill. The slider knob turns dark.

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
| `tv_title` | 36 / 42 | 750 | 118% | First run and the start hint on TV |
| `tv_name` | 40 / 46 | 650 | 100% | Visual name on TV |
| `tv_row_title` | 28 / 34 | 650 | 100% | Titles of sheets, sections, and library rows on TV |
| `tv_button` | 26 / 32 | 550 | 100% | Buttons, Settings rows, messages, the flashing warning on TV |
| `tv_author` | 26 / 32 | 400 | 100% | Author and paragraphs on TV |
| `tv_card_name` | 22 / 28 | 550 | 100% | Library cards, second lines, badges, and the performance readout on TV |

Nearest available static weight is fine (400, 600, 700). The title styles and `section` use the one wide instance, 700 at 115%. TV screens use only the TV styles, so nothing there is smaller than 22 dp (33 px at 1080p), except a text that shrinks a little to fit its place. Long names get an ellipsis at the end and never wrap or overflow.

Android's font size setting scales text, up to 1.3 times (`Viewport::text_scale`). Text rows grow with it, buttons and icons do not. TV ignores it.

### Icons

[`assets/icons/ui/`](../../assets/icons/ui/): 23 icons, 24x24 view box, 2 dp white stroke, round caps; the music icons are also filled, which sets them apart from the chevrons. Tint them in code. The app logo is `assets/icons/spectrae_foreground.svg`; it keeps its own colors. It is a spectre with a spectrum for a face: five equalizer bars from violet to orange (`#7A2BE0`, `#B5269E`, `#DB2B62`, `#E8481F`, `#E07400`) on a white body whose hem is a sound wave. The Android launcher icon is the same drawing on `solid`. The themed icon is one color with the bars cut out. Icon files must not use `clipPath` or masks, which the rasterizer ignores.

## Form factors

Pick the first rule that matches. Sizes are in dp after removing display cutouts and system insets.

| Layout | When | Controls | Library, Settings, About, Listening to | Mood |
|---|---|---|---|---|
| TV | `Viewport::is_tv` | TV panel | Library full screen, the others in a side panel | Panel replaces the controls |
| Bar | Landscape, height < 600, and width >= 680; or pointer input and width >= 840 | One row along the bottom | Touch: [drawer](#drawers). Pointer: right panel | Same, bottom aligned as a panel |
| Wide dock | Width >= 600 | Stacked panel, 452 wide, centered | Touch: drawer. Pointer: right panel | Same, bottom aligned as a panel |
| Dock | Otherwise | Stacked panel, full width minus 16 each side | Drawer | Drawer |

- Every layout has its buttons in one order: [Never show this preset again](#never-show-this-preset-again), Like, Library, Previous, Stay, Next, More, mood, [music](#music), and on desktop Full screen. Previous, Stay, and Next are always in the center. Focus and TalkBack follow the same order.
- Touch means an Android phone, foldable, or tablet; pointer means the desktop. The host says which (`InputMode`), so a tablet and a desktop window of the same size differ.
- Right panel (desktop and TV only): width `min(440, width / 2)` (400 in the wide dock), 16 from the edges, radius 26. In the wide dock it sits at the bottom, near the controls, and is at most 600 high.
- Below 480 high (not on TV), Library, Settings, and About give their height to the content: the title uses `sheet_title`, the gaps shrink, the library chips move into the header row between the title and Close (touch only, when at least 160 wide is left for them; Left and Right then walk the chips and Close as one row), and Settings and About replace their section headers with dividers.
- `Listening to`, Settings, About, and the license texts scroll when their rows do not fit, by wheel, drag, arrows, remote, and TalkBack. The focused row stays in view.
- Library, Settings, Listening to, About, and license texts show a 3 dp scroll indicator in the right gutter when their content overflows. It is visible as soon as the drawer or desktop side panel opens. The thumb's length shows how much content fits, with a minimum size for long lists, and its position follows the scroll offset. The indicator takes no input or focus and is hidden from screen readers. TV sheets have no indicator.
- The controls are hidden while any sheet is open, in every layout. A tap on the visual beside or above it closes it, like Back.
- The reference foldable is about 750x832 dp when open, the reference tablet 820x1180.
- Below 320 wide (narrow split screen), lay out at 320 and scale the result down. This size only has to stay usable, and the gallery does not cover it.
- Fold, unfold, rotation, and split screen switch layout live and keep the open sheet and its scroll position. A license text stays at the same words, although its lines break elsewhere, and the Library at the same visuals, although the number of columns changes.

### Dock

![Foldable](mockups/foldable-controls.jpg)

Radius 30, `pane` fill, 20 from the bottom (28 in the wide dock), padding 18 top, 16 sides, 6 bottom.

1. Name and author on the left; [Never show this preset again](#never-show-this-preset-again) (52) and Like (52) on the right, 12 apart.
2. Library (52), Previous (56), Stay (76), Next (56), More (52), spread evenly.
3. A 48 high full-width button: mood in bold, a dot, then `13 s` (`Everything · 13 s`), then a chevron. It opens the mood sheet.
4. A `line` divider and the 48 high [music](#music) row: `Music` on the left, its three buttons on the right.

Below 480 high (half of a split screen) the music shares row 3 instead: the mood button stacks its two texts on the left, then a vertical divider and the three buttons, without the word.

Below 380 wide the row above does not fit. There the panel sits 8 from the sides with 8 padding, and the buttons shrink to 48, 48, 64, 48, 48. That leaves gaps of 8 at 320 and 18 at 360.

### Bar

![Landscape](mockups/phone-landscape.jpg)

Radius 26, 14 from the edges (28 on desktop). Three groups: name, author, Never show this preset again (48) and Like (48), 12 apart; Library (48), Previous (52), Stay (68), Next (52), More (48), as in the dock; mood button, a vertical divider, `Music` with its three buttons, and on desktop Full screen (48). The Stay group is centered when both sides fit; otherwise the right group keeps its natural width and the name gets the rest, with an ellipsis.

- Below 1000 wide, or 1440 with the music beside it, the mood button stacks its two texts.
- Below 1000 wide the music leaves out the word `Music`. Where it would leave the name less than 110 (below about 900 wide, so on many phones), it moves to a second row, with the word.
- A second row holds the name and author on the left and the music on its right, so the name has the room that the first row lacks. Large text does not make that row taller: it takes from the padding below.
- Where the buttons alone leave the name less than 110 (below about 845 wide), the name is in the second row without music too, which makes the bar taller.

### TV

![TV controls](mockups/tv-controls.jpg)

- The panel has radius 36.
- Text, buttons, and the focused item stay inside the 5% safe area: 64 left and right, 36 top and bottom, focus outline and scale included. The preview picture and cards that are scrolled partly out of view may reach the screen edge.
- Controls: name (40) and author on the left, ring and `14 s · Calm` on the right, then one row of 68 high labeled buttons: Like, Library, Previous, Stay, Next, More, Mood. Before them is a round one with only the crossed-out eye, because its words are too long for the row: while it has the focus, `Never show this preset again` stands in place of the author. First focus is Next. Never label a button `Back`: that is a key on the remote.
- More opens Settings, as on the phone. The panels on the right are 520 wide.
- Focus is a white fill with dark text, in the controls and in every sheet. On a mood card it is a 5 dp white outline, on a library card also a 1.06 scale. See [Selected, on, and focused](#selected-on-and-focused).
- Library: the focused visual fills the top 300 dp with its name on a `pane` label. Below, one row per group in this order: Liked (if any), Calm, Flow, Wild. Cards are 226x127, 20 apart. Left and Right move in a row, Up and Down move between rows and scroll. Hidden visuals are in no row; `Hidden visuals` in Settings brings them back.

![TV library](mockups/tv-library.jpg)

## Behavior

### Drawers

Library, What plays next, Settings, Listening to, About, and the license texts are drawers on every touch screen (phone, foldable, tablet, upright or turned) and in desktop windows narrow enough for the dock. All follow one set of rules. First run (full screen) and [No sound yet](#no-sound-yet) (a card) are not drawers, and TV has none.

- It touches the bottom edge and spans the width. Only its top corners are round (radius 26), and it fills the inset below its content. The handle is 36x4, `ink_secondary`, 8 below the edge (5 below 480 high). Below it are the title and `Close`.
- Height: as high as its content, and at most 75% of the screen; the Library always has the full 75%, and what does not fit scrolls. On screens lower than about 640 a drawer may be higher, up to a 64 strip of the visual, which has room for a message.
- Rows and texts, with the title and `Close`, stay at most 560 wide, in the middle. The Library uses the whole width for [more columns](#library).
- The visual keeps moving above it. A tap there closes the drawer, like `Close` and Back, a sideways swipe there still changes the visual, and messages show there.
- Opening slides it up from below the screen over 220 ms, closing slides it down again, both without a fade.
- Dragging down closes it. It follows the finger, down and back up, and goes on from there when the finger lifts: it closes when a third of its height is gone or after a downward fling (at least 400 dp/s), and otherwise springs back. An upward fling always brings it back.
  - From what scrolls, this works only when the drag begins with the list at the top and sets out downwards. A drag that begins lower only scrolls, also once it reaches the top, and so does its momentum.
  - From the handle, the title, `Close`, the chips, and what does not scroll it works at any time. Taps, the chips' sideways scroll, and the sideways drag of the bass slider stay.
  - No drag presses what it began on. A second finger, a touch that Android takes away, or leaving the app lets the drawer spring back; a rotation opens it fully at once. A drag that starts in Android's gesture areas never moves it.
  - It does the same as `Close`: Listening to goes back to Settings, a license text to About. The mouse has no such drag, and side panels only scroll.
- From one drawer to another (Settings to About, and back), only one drawer is ever seen to move. The new one stands at once where the old one was, and the old content fades out on it.
  - With the same height the drawer stays still and only its content changes.
  - A higher one grows from the old edge to its own in 220 ms. A lower one is in its place at once, while the old one fades out above it.
  - After a drag, the one below takes over where the finger let go and rises to its place.
  - With reduced motion the new one is simply there.

### Overlay

- Hidden at start. Shown by a tap, a click, `Space`/`Tab`, or OK on a remote.
- Hides after 5 seconds without input, 8 on TV. There is no setting for it. Any input restarts the timer, pointer movement included. An open sheet or a visible Undo pauses it.
- A tap on the visual hides the overlay.
- On touch screens, dragging the controls down hides them. The drag starts anywhere on their panel, buttons included, once the finger moves 24 downwards; a smaller slip is still a tap. The panel then follows the finger, down and back up, and is let go as a [drawer](#drawers) is: it leaves when a third of the way from its upper edge to the bottom of the screen is gone or after a downward fling (at least 400 dp/s), and otherwise springs back. Such a drag presses nothing, and the controls do not hide by themselves under the finger. A drag that starts in Android's gesture areas, or on the visual, does not move them. The mouse and the remote have no such drag.
- Changing the visual by swipe, arrow, or by itself never shows a hidden overlay.
- Back order: sheet, then controls, then leave the app. Closing a sheet shows the controls.
- A sheet opened from Settings (mood, sound source, About) returns to Settings when it closes. A license text opened from About returns to About. Nothing nests deeper than that.
- While a full-screen `solid` screen covers the visual (Library on TV, first run everywhere), the engine does not render. Sound analysis goes on. Beside a panel and above a drawer, the visual keeps moving, but does not change by itself while a sheet is open.
- Motion: 220 ms ease-out, 18 dp upward slide with a fade, for the controls, side panels, and full-screen views; they leave the same way. [Drawers](#drawers) slide their whole height instead and do not fade. From one to another both move at once, so the screen is never empty. Messages fade without sliding. Everything reacts from the first frame, and what is leaving reacts to nothing. The first-run warning appears at once. None of it moves by itself when the system asks for reduced motion: a drawer or the controls still follow a finger, then open or close at once.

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
| Settings | none | `S` | Menu |

With the controls shown, arrows on a remote move the focus instead. On a keyboard, arrows keep their meaning while only the controls are shown; `Tab` moves the focus and `Enter` or `Space` presses. With nothing focused, `Space` only shows the controls, and on the first-run screen it does nothing while `Enter` presses `Start`. There is no text entry, so `Space` never types. In an open sheet, arrows move the focus and scroll. Other keys: `Z` is Undo while it is offered, `B` hides the visual, `M` opens the mood sheet, `S` opens Settings, `F`/`F11` full screen, `Q` quits.

On a remote, a held key repeats only where the arrows move the focus or scroll: it never runs through visuals, and OK and Back act once. Menu opens Settings from the visual or the controls and closes it again; over another sheet it does nothing. The remote's music keys (play, pause, previous, next, rewind, fast forward) have no action in Spectrae and go on to the app that plays.

Touch thresholds keep the current values (tap slop 24 dp, swipe at least 64 dp and 1.5 times the other axis). A second tap within 260 ms and 48 dp is a double tap, so a single tap on the visual acts after 260 ms, whether the controls are shown or not. Buttons, and the area beside an open panel, react at once. A tap followed by a swipe does both; a button pressed within that time replaces the waiting tap. Swipes start on the visual: a drag that starts on a panel or button, inside the library, or on a full screen is never one (one down in a drawer may [close it](#drawers), one down on the controls may [hide them](#overlay)). Swipes that start in Android's system gesture area, and at least 24 dp from every edge, are ignored.

### Never show this preset again

A crossed-out eye beside the heart, as large as the heart. `Never show this preset again` is its name for screen readers, its tooltip, and the text TV shows while it has the focus.

- It hides the visual that is playing, moves to the next one, and shows `Hidden: <name>` with `Undo`. The controls stay open.
- It is on the far side of the heart, 12 away from it, and the heart never moves into its place. A second press within 0.4 s does nothing, so a double tap does not hide two visuals.
- When a hidden visual plays because nothing else is left, the button is not there.
- `B` does the same from the visual, the controls, or a sheet, which it closes.
- The [Library](#library) lists what is hidden and brings it back. On TV that is a row of [Settings](#settings).

### Music

Three buttons for the music another app plays (Spotify, for example): `Previous song`, `Play music` or `Pause music`, and `Next song`. They are in the controls, never a tap further away.

- They must not be taken for Previous and Next visual: they have their own labelled group behind a divider, away from the center, with the usual media icons, filled, 22 dp, in `ink_secondary`. The touch targets stay 48.
- A press keeps the controls open and restarts the time until they hide. It shows no message: the music itself answers. With nothing to play, nothing happens.
- The middle button shows what a press does, from whether music is playing now. A host that cannot know (Windows) shows one icon for both, `Play or pause music`.
- A host that cannot control other apps (Linux) has no music group at all. TV has none either: the remote has these keys, and Spectrae passes them on to the player.
- No song title, cover, position, volume, or choice of player: on Android they need access to the user's notifications.
- No keyboard shortcuts: the letters that fit are taken by the visuals, and keyboards have media keys.

### Changing by itself

- Every 20 seconds by default; choices are 10 s, 20 s, 1 min, 5 min. Another stored interval selects none and shows in the label: `Change visual every: 45 s`.
- The orange ring around Stay fills from 0 to 100% over that time. The text counts down in whole seconds, or minutes above 90 s.
- Stay on: the ring button gets the orange outline, its pin is filled (an outlined pin when off), and the text reads `Staying` (`Everything · Staying`). Next and Previous still work and Stay remains on.
- Any change of visual restarts the timer. An open sheet pauses it.

### What plays next

![Mood](mockups/phone-mood.jpg)

Five pools: Calm, Flow, Wild, Everything (default), Liked.

| Mood | `avg_motion` from triage | In the current pack of 473, without Spectrum bars |
|---|---|---|
| Calm | < 0.020 | 254 |
| Flow | 0.020 to < 0.045, or unknown | 149 |
| Wild | >= 0.045 | 70 |

- Picking a pool takes effect at once: if the current visual is not in it, change to one that is. The sheet stays open.
- Picking an empty pool changes nothing and shows `Like a few visuals first` for Liked, or `No visuals in this mood` for a mood.
- Picking a visual in the library plays it even when it is outside the pool; the next automatic change goes back to the pool.

### Skip flashing visuals

Off by default. It is on the first-run screen, next to the warning, and in Settings.

- It leaves out visuals that flash more than 3 times per second in the triage measurement (#93). A visual without a measurement counts as flashing.
- It applies at once, before the first visual is picked and when the current one is affected, and to all pools and to Next. If nothing is left in a pool, Everything is used; if nothing is left there either, Spectrum bars plays, even if the user hid it.
- Previous skips them too. The library still lists them, with a `Flashes` label on the card while the option is on. A tap there plays the visual.
- The text is `Leaves out most fast, strobing ones`. Never claim that it makes the app safe: music and transitions can flash in ways the measurement does not see.

### Spectrum bars

One visual among the others: a card in the library with a picture, a name, and no author, after the visuals of the pack. The app draws it itself, so it is there even when no preset works.

- It is in All, in Everything, in Calm (its measured motion), and in Liked when liked. Next, Previous, Stay, Like, Never show this preset again, Undo, and Restore all treat it like any visual.
- When the user hid or skips every other visual, it plays, even if it is hidden itself. `Never show this preset again` is then left out, and a like also brings it back.
- It has no file, so Export liked leaves it out.
- An update from a version with the `Style` setting on Spectrum bars opens once on this visual with Stay on. After that it starts like everyone else.

### Library

![Library](mockups/phone-library.jpg)

- Chips: All, Liked, Calm, Flow, Wild, Hidden, each with its count. They filter the grid and do not change the pool. The library opens with the chip of the current pool selected and in view (All for Everything, and also when the pool lists nothing). TV has rows instead of chips and always shows them all. When they do not fit in one row, they wrap onto more rows on the desktop, so a mouse reaches all of them. On touch screens they scroll sideways, with the last one cut to show that, and choosing one also brings the edge of the next into view.
- It opens with a whole row at the top and the playing visual in view, as near the middle as that allows. At the end of the list the last row comes first, so the top one may be cut. Scrolling by hand stops anywhere.
- It is a [drawer](#drawers) on touch screens and in narrow windows, a right panel in wide desktop windows, and full screen on TV.
- 16:9 cards (radius 14) in two columns, or in a drawer as many as fit at least 190 wide each: three on the foldable, four on a phone in landscape, three and five on a tablet. Each has a thumbnail, name, author, and a heart badge when liked. The visual that is playing has a 3 dp orange outline.
- A tap plays the visual, closes the library, and shows the controls.
- Hidden visuals are only under `Hidden`, and counted only there. A press on one of these cards restores it and never plays it: a `Restore` label on the picture says so, and a screen reader starts with that word. The card leaves the list, the list stays open, and `Restored: <name>` offers `Undo`. The whole card is the button, so touch, mouse, keyboard, and TalkBack all have one target per visual. A second press within 0.4 s does nothing, because the next card is already in that place.
  - `Restore all`, a 48 high `raised` button across the panel, is between the chips and the cards and stays there while they scroll. It is there only when something is hidden.
  - With a keyboard, the focus stays in the list after a card is restored, on the card that took its place. Left from the first column goes to `Undo`.
  - Empty: the icon of the button above `Nothing hidden. "Never show this preset again", beside the heart, moves a visual here.`
- A visual without a thumbnail has a plain `raised` picture, with its name below as usual.
- Empty Liked names the gesture of the input. Phone: `Nothing liked yet. Double-tap a visual while it plays and it shows up here.` Desktop: `Nothing liked yet. Click the heart while a visual plays and it shows up here.` TV has no chips to reach an empty Liked view, so it has no such text.

### More

Opens [Settings](#settings). There is no menu in between. Back returns to the controls, with the focus on More.

### Messages

One at a time, centered above the controls, `pane` fill, radius 26, 52 high.

| Message | When | Time |
|---|---|---|
| `Liked. It will come up more often` | Like added; also a large heart for 700 ms, centered or just above the message when space is short | 2.2 s |
| `Removed from Liked` | Like removed | 2.2 s |
| `Hidden: <name>` + `Undo` | After Never show this preset again. A long name ends in an ellipsis and never pushes Undo out | 6 s |
| `Restored: <name>` + `Undo` | After a press on a hidden visual in the Library | 6 s |
| `Restored 12 visuals` + `Undo` | After Restore all in the Library, on TV in Settings | 6 s |
| `Like a few visuals first` | Liked picked while empty | 2.2 s |
| `No visuals in this mood` | Empty mood picked | 2.2 s |
| `Could not open a browser` | `Source code` or `Privacy policy` in About found no browser, as on many TVs. The row shows the address | 2.2 s |
| `Could not save likes and hidden visuals` | Storage failed. They hold until the app closes, and the next change tries again | 2.2 s |
| `Tap for controls, swipe to change` | Once, after first run. Desktop: `Click for controls`. Not on TV | 2.2 s |

Opening a sheet clears the message. A newer message replaces the current one, except that only another message with Undo replaces one with Undo, so Undo is never lost early (a like during that time still shows the heart, and the result of an import or export shows after it). Undo of `Hidden` restores the visual and goes back to it. Undo of `Restored` hides exactly the visuals that were hidden before, and moves on if one of them is playing; the Library or Settings stays open. Undo works with a tap, with `Z`, and on TV with OK: the focus moves to it when it appears, and Left and Right move between it and the list. When it goes while Settings is open, the focus returns to the `Hidden visuals` row, or to `Performance readout` while nothing is hidden. Above a drawer the message sits on the visual. Where the strip is too low for it, it sits over the bottom of the drawer on an opaque background and takes the taps on it. The message stays for its full 6 seconds even if the controls are hidden meanwhile. With **Keep the screen clean** on, no message or heart appears while the controls are hidden, except those with `Undo`, and "No sound yet" does not open by itself.

### No sound

![No sound](mockups/phone-no-sound.jpg)

Opens once when no signal arrived for 10 seconds after start, over the visual. `No sound yet`, `Play something in any music app. The visuals join in by themselves.` Buttons `Use microphone` and `Got it`. It closes by itself when sound arrives. On desktop and TV the text is the same, without `Use microphone`: only Android phones have a microphone to switch to.

Without the Android microphone permission neither source works, so the sheet changes on phones and TV: `Spectrae needs microphone access to hear your music.` with `Allow access` and `Got it`. `Allow access` asks again, or opens the app's page in Android settings when the system no longer shows the dialog. Coming back with the permission granted starts the capture without a restart.

### First run

![First run](mockups/phone-first-run.jpg)

One screen, before any visual moves, that covers both the audio permission (#69) and the flashing warning (#71). It is the same on phones, foldables, and Fire TV, where it comes before the start hint and the first focus is `Allow and start`:

- The background is a still image or `solid`, never a running preset.
- Title `Let the visuals hear your music`. Text `Your device will ask for microphone access. Spectrae needs it to follow what's playing. Sound stays on this device.`
- Warning: `Some visuals flash quickly and may trigger seizures in people with photosensitive epilepsy.` It is `ink`, at least `body` size, and above the buttons.
- Below the warning, the switch `Skip flashing visuals`, off. It is the same setting as in Settings and applies before the first visual is picked.
- `Allow and start` accepts the warning and then shows the system dialog. `Try it with a demo beat`, a `raised` button under it, accepts the warning and starts on the synthetic click track without asking.
- The demo beat plays until the user picks another source under `Listening to`, starts the `Microphone` shortcut, or closes the app. It is not stored. The next start listens to the device, and without the permission ends in `No sound yet` with `Allow access`.
- Denied: start anyway, then show `No sound yet` with `Allow access`.
- Desktop needs no permission: it shows the warning, the switch, and one `Start` button. Selftests and headless runs never show this screen.

### TV start

![TV start](mockups/tv-start.jpg)

For 8 seconds after each start, or until the first key, after the first-run screen if there is one: a drawing of the remote's keys, `Put some music on and sit back`, `Visuals change on their own. OK shows the controls, Back hides them.`

### Settings

![Settings](mockups/phone-settings.jpg)

| Section | Row | Control | Default |
|---|---|---|---|
| Sound | Listening to | Change: opens a list with this device, microphone, and demo beat. Desktop lists its output devices instead of this device. Desktop and TV list no microphone. Without the permission the row reads `No microphone access` and the button is `Allow` | This device |
| | Reaction to bass | Slider 0 to 200%, step 10 | 100% |
| Playback | What plays next | Change: opens the mood sheet | Everything, every 20 s |
| | Skip flashing visuals | Switch; `Leaves out most fast, strobing ones` | Off |
| | Keep the screen clean | Switch | Off |
| Your visuals | Add visuals | `.milk` files or a `.zip`. No button in a desktop window without OpenGL: `Works only with OpenGL` | |
| | Export liked | One `.zip`. No button while there is nothing to export: `Nothing liked yet`, or `Built-in visuals have no file` | |
| | Hidden visuals | TV only, where the Library has no chips. Restore all, with a count; offers Undo. No button at `None hidden` | |
| Advanced | Performance readout | Switch: `120 fps, scale 1.00, system sound` at the top left | Off |
| | V-sync | Switch, desktop only; `Waits for the display, so nothing tears`. No switch when the graphics driver refuses the change: `On. The graphics driver does not turn it off`, or `Off. The graphics driver does not turn it on` | On |
| | Frame limit | A five-part switch below the text, `No limit`, `180 fps`, `120 fps`, `60 fps`, `30 fps`; `Fewer frames mean less heat and power use` | No limit |
| | About | Open: shows [About](#about). The row reads `Version 0.2.0` | |

Changes apply at once and survive a restart, except the source under `Listening to`. Every start listens to this device, and the microphone runs only after it is chosen in that run, in the app or with the `Microphone` shortcut. Desktop keeps the chosen output device. The mark in the list and the name in the row are the source in use: when the microphone cannot start or stops working, they go back to this device. Choosing the demo beat stops the microphone.

On an Android phone, long-pressing the app icon offers two shortcuts, `Default capture` and `Microphone`. `Microphone` starts Spectrae on the microphone. That shortcut and the choices in the app are the only ways to the microphone: another app cannot select it.

No control looks disabled. One that can do nothing now is not there, and its row says why.

### About

A list like Settings, with the same panel, rows, and scrolling. From top to bottom:

- The logo, `Spectrae`, and the exact version: `Version 0.2.0` in a release, `Version 0.2.0-dev (abc1234)` in a build from source, where the commit is the one it was built from and `modified` follows it when files had changed.
- The copyright, the license (`AGPL-3.0-only`), and that there is no warranty.
- `Source code`, with the address as text for devices without a browser. `Open` shows it in the browser.
- `Privacy policy`, in the same way, on every platform. It is the page on the website (`site/privacy/`), whose address never changes.
- `Flashing images`: the warning of the first-run screen, in the same words.
- `Licenses`: `GNU AGPL 3.0`, `GNU LGPL 2.1`, and `Notices`, each with `Read`. A copy of the app without the files has no button there, and the row says `Not in this copy of the app, see the source code`.

`Read` opens the whole text offline in the same panel, with the name of the license as the title. It is one more level because the texts are tens of screens long: inside About they would bury every row below them. Up and Down scroll it by half a screen while the focus stays on Close, and closing it returns to the same row of About.

## Desktop

![Desktop](mockups/desktop-controls.jpg)

Same as the bar layout, plus: hover lightens a button to `rgba(255, 255, 255, 0.2)`, a tooltip after 500 ms gives the name and the key, the wheel scrolls open lists, and the cursor hides with the overlay in full screen. Moving the mouse brings the cursor back for 2 seconds but does not show the controls.

## Quality gates

- `./x gallery` covers phone portrait (360 and 320 wide), phone landscape, foldable, tablet (820x1180 and turned), desktop, and TV, plus phone portrait at text scale 1.3, with zero violations: no text overflow, contrast, touch targets of at least 48 dp, focus reachability, TV safe area. A unit test repeats the text checks in Italian, and in Italian at text scale 1.3 at every size but TV.
- The gallery repeats the screens with the most words in Italian. A unit test lays out every scene in Italian at every size, and at text scale 1.3 also on the 320 wide phone and in landscape: nothing overflows or overlaps, and no text of the app is cut.
- Every control has an accessible label in the widget model, even when it shows only an icon. The app draws its own UI; on Android the screen reader bridge exposes these labels to TalkBack (see [`docs/design.md`](../design.md)).
- Showing or updating the overlay never drops a frame on the reference phone (Samsung SM-F966B).

## Rejected alternatives

- **Press and slide** (four actions around the finger): fast once learned, but nobody discovers it and the finger covers the visual.
- **Filmstrip** (thumbnails in the main panel): turns a lean-back app into a browser and needs many textures in the panel.
