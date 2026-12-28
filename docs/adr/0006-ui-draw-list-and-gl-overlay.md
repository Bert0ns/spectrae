# ADR-0006: One draw list, vector text, and a GL overlay renderer

- **Status:** Accepted
- **Date:** 2026-12-16

## Context

The approved UI ([`docs/ui/spec.md`](../ui/spec.md)) needs real type, icons, thumbnails, and a ring that moves while the controls are shown. The current overlay cannot do this well:

- Text is a 5x7 bitmap font scaled by whole numbers.
- `DrawList` keeps all rectangles in one list and all text in another, so a sheet cannot cover the text below it.
- The host rasterizes the overlay on the CPU at up to 1024 px on the long edge, uploads it whole on every change, and stretches it. That was the fix for an earlier stall. It makes text soft, and a moving ring would upload megabytes several times per second.

## Decision

1. **`compute_layout()` and `DrawList` stay the single description of the UI.** Lints, hit tests, focus, the gallery, and every renderer read the same data.
2. **`DrawList` becomes one ordered list of commands:** rounded rectangle, text run, icon, image, and arc. Later commands cover earlier ones.
3. **Text uses Archivo through `stb_truetype`, icons use SVG files through `nanosvg`.** Both are single headers with permissive licenses (public domain or MIT, and zlib). Font instances and icons are embedded at build time, so `ui/` needs no file access and works headless. Text measurement uses the same font data as drawing.
4. **Two renderers.** `SoftwareOverlayRenderer` stays for the gallery, tests, and hosts without GL. A new `GlOverlayRenderer` in the `spectrae_shell_gl` library draws the same commands at native resolution: rounded rectangles and arcs from signed distances in the shader, glyphs and icons from one alpha atlas, thumbnails and the multicolor logo from RGBA textures. Only new glyphs and images are uploaded.
   - GLES 3.0 cannot index samplers per instance, so each image command is its own draw call and splits the batch around it. At most about 20 images are visible at once, so this is cheap enough. If it is not on Fire TV, put thumbnails in a `GL_TEXTURE_2D_ARRAY`.
   - The list holds layout, not animation. The arc for the time left carries an animation tag, and whatever fades or slides carries its surface, and the renderer reads their current value when it draws. They never force a new layout or upload.
5. **A hidden overlay still costs nothing:** no layout, draw call, or upload.
6. **A covered visual costs nothing either.** While an opaque full-screen screen is open (the library on TV and the first run; sheets on phones are drawers since #221), the host skips the engine's frame. Those frames are kept out of the adaptive resolution governor.

Rejected: Dear ImGui, because it would bring a second layout and input model that the lints and the gallery cannot see; an icon font, because building one adds a font toolchain; native Android views, because the UI must be the same C++ on every platform.

## Consequences

- The two renderers can drift. A test renders the same scenes with both and compares them within a tolerance.
- The APK grows by about 300 KB of subset fonts.
- `stb_truetype` does not read variable fonts, so the repository holds static instances and the script that makes them.
- The notices shipped with the app must list Archivo, `stb_truetype`, `stb_image` (it decodes the thumbnails), and `nanosvg`.
