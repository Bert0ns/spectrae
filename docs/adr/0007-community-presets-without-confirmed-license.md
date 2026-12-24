# ADR-0007: Ship community presets and textures without a confirmed license

- **Status:** Accepted
- **Date:** 2026-12-16

## Context

Most of Spectrae's visuals come from community work:

- Every package ships the preset pack: 469 community `.milk` presets with 7 textures, and 4 presets written for Spectrae ([below](#spectraes-own-presets)). This ADR's risk is about the community files only. The releases v0.1.0 and v0.2.0 hold an earlier pack of 32 presets.
- The repository carries the full collections: `assets/presets.zip` (9,795 presets from [presets-cream-of-the-crop](https://github.com/projectM-visualizer/presets-cream-of-the-crop) at commit `0180df21f5e0bd39b9060cc5de420ed2f1f9e509`) and `assets/textures.zip` (66 textures from [presets-milkdrop-texture-pack](https://github.com/projectM-visualizer/presets-milkdrop-texture-pack)).

Neither has a confirmed license. Checked on 2026-12-22:

- The preset collection's [`LICENSE.md`](https://github.com/projectM-visualizer/presets-cream-of-the-crop/blob/master/LICENSE.md) says:

  > Milkdrop presets were, in almost all cases, not released under any specific license. Theoretically, each preset author holds the full copyright on any released presets. Since the presets were freely released and have been used in so many packages and applications in the past two decades, it is safe to assume them to be in the public domain.

  The projectM team removes a preset from future releases of the collection if its author asks.
- The texture pack states no license. Its README says it holds the textures originally released with MilkDrop and others that many presets use.

## Decision

1. **Keep the community presets and textures, and add more over time.** Spectrae follows the upstream assumption that freely shared presets are in the public domain, and accepts the remaining copyright risk.
2. **They are not under Spectrae's license.** `AGPL-3.0-only` ([ADR-0005](0005-agpl-3-only-license.md)) does not cover them. `NOTICE.txt`, in every package and under About in the app, says so, and [`assets/NOTICE.md`](../../assets/NOTICE.md) says it for the two archives.
3. **Credit the authors.** `tools/pack/build_notice.py` lists every bundled preset with its author, read from the pack manifest, and a test fails while the committed `NOTICE.txt` is stale. The author is the part of the preset name before the first ` - `. A name without it gets an entry in `NAMED_AUTHORS` (`tools/pack/build_pack.py`) only if the name or the file says who made it, and is `unknown` otherwise. The textures name no author.
4. **Removal requests come through the website's [contact form](https://bert0ns.github.io/spectrae/contact/) ([ADR-0008](0008-contact-form-shared-backend.md)) or [GitHub Issues](https://github.com/Bert0ns/spectrae/issues).** No email address is published.

## Spectrae's own presets

The presets in `assets/visuals/` (Event Horizon, Lotus, Northern Lake, and Silk Threads) were written from scratch for Spectrae, with no code from community presets or shader sites and no texture files. They are part of Spectrae and under `AGPL-3.0-only`, like the rest of the source. The pack manifest gives them `"license": "AGPL-3.0-only"`, a field that no community preset has, and `NOTICE.txt` lists them apart from the community presets, before the third-party notices. The project can also use pictures of them in a store listing, which it cannot do for community presets.

## Removal requests

A rights holder sends a message or opens an issue that names the presets or textures. The request does not have to argue the legal status. The maintainer then:

1. Excludes each preset that the pack ships. This drops it from `tools/pack/preset_list.txt`, removes its file and picture from the pack, drops textures that nothing else samples, and rewrites `NOTICE.txt`. It needs Python only and takes seconds:

   ```sh
   python3 tools/pack/build_pack.py --exclude "<preset name>"   # repeat --exclude for several
   ```

   To remove a texture, exclude every bundled preset that samples it. This lists them for `clouds`:

   ```sh
   grep -liE 'sampler_((fw|fc|pw|pc)_)?clouds\b' hosts/android/app/src/main/assets/presets/presets/*.milk
   ```

2. Deletes the file from the repository's archive, including remixes of it that the request covers. `-nw` keeps `[` and `]` in a name from acting as wildcards:

   ```sh
   unzip -Z1 assets/presets.zip | grep -F "<preset name>"
   zip -d -nw assets/presets.zip "<path printed above>"   # textures: assets/textures.zip
   ```

3. Replaces screenshots in `docs/` or `site/` that show it, runs `./x check`, and merges the change. If a mood falls below the floor in `tests/unit/test_preset_manifest.cpp`, another preset takes the place.
4. Tags a new release ([releasing.md](../releasing.md)) and answers the request with its version. Installed apps drop the preset when they update.

## Risks

- Free sharing is not a license or a public domain dedication. An author keeps their rights and can object at any time.
- A rights holder can send a takedown notice to GitHub or an app store instead of asking here, which can take the repository or a listing offline before the maintainer acts.
- Credits come from preset names, so a remix can credit the wrong person or leave people out.
- Removal covers the current tree and later releases. Published releases, git history, forks, and copies already downloaded keep the file.
- A preset that upstream removes stays in the pinned archive until someone updates or edits it.
- Spectrae cannot license these files to anyone, so a commercial license of Spectrae would not include them. Its own presets are not affected.
