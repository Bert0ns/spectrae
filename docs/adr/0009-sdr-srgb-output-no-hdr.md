# ADR-0009: SDR sRGB output, no HDR or wide gamut

- **Status:** Proposed
- **Date:** 2026-12-22
- **Issue:** [#48](https://github.com/Bert0ns/spectrae/issues/48)

## Context

Issue #48 asks how Spectrae behaves on HDR and wide-gamut screens, and whether it should offer HDR output. The state of the code is in [Output color and range](../design.md#output-color-and-range): every buffer up to the swapchain holds 8-bit sRGB values, and no surface is tagged with a color space.

Each claim below is marked by where it comes from:

- **[code]**: read in this repository, SDL 3.2.30, or libprojectM 4.1.8.
- **[docs]**: official documentation or platform source, linked.
- **[llvmpipe]**: measured for this ADR on Mesa's software renderer.
- **[unmeasured]**: expected, but not checked on a real screen.

No physical device was used. Nothing here about how a screen looks has been measured.

### What the presets need

MilkDrop presets draw each frame on top of the previous one. libprojectM keeps that feedback image in `GL_RGBA` with `GL_UNSIGNED_BYTE`, so every pass rounds to 8 bits and clamps to [0, 1] [code]. Presets rely on this: of the 100 in the pack, 72 have an additive wave or shape, and 27 of the 40 with a warp shader have no `saturate`, `clamp`, or `min` in it [code, text search]. The invert, solarize, and brighten filters blend with `ONE_MINUS_DST_COLOR`, which is negative above 1.

To see what more precision does, a local build of libprojectM, never committed, switched its 8-bit color buffers (feedback, flip copy, and blur) to `GL_RGB10_A2` or `GL_RGBA16F`. `spectrae_triage` then rendered every second preset of the pack (50) for 300 frames at 160x90 with the usual click track, and compared the mean luminance of each run with the 8-bit one [llvmpipe]:

| Preset buffers | Range | Mean luminance moved by more than 0.05 | By more than 0.1 | Largest change |
|---|---|---|---|---|
| `GL_RGB10_A2` | clamped | 3 of 50 | 1 | 0.26 to 0.65 |
| `GL_RGBA16F` | not clamped | 22 of 50 (13 brighter, 9 darker) | 16 | 0.27 to 0.93 |

With 16F some presets run away to white (`Flexi - color drops julia layer`, `Zylot Shifter - Tartan Silent Heaven Mix`) and others go black (`Roosta - Bursting Flood`, 0.17 to 0.00). Mean luminance misses changes that keep the average, so these counts are a lower bound. The clamp and the rounding are part of the artwork.

## Options

### (a) Change nothing

Costs nothing. Our colors are right wherever the system treats untagged content as sRGB:

- **Android:** AOSP gives a surface without a color space `HAL_DATASPACE_UNKNOWN` ([EGL wrapper](https://android.googlesource.com/platform/frameworks/native/+/refs/heads/main/opengl/libs/EGL/egl_platform_entries.cpp)), and SurfaceFlinger treats that as sRGB ([`Layer.cpp`](https://android.googlesource.com/platform/frameworks/native/+/refs/heads/main/services/surfaceflinger/Layer.cpp)) [docs]. A vivid screen mode chosen by the user can still saturate every app [unmeasured].
- **Windows:** with HDR or Auto Color Management on, apps that do not target a wider gamut are [mapped to sRGB](https://devblogs.microsoft.com/directx/auto-color-management/) [docs]. With both off, Windows does not color-manage apps, so a wide-gamut monitor oversaturates Spectrae like every other unmanaged app [docs, unmeasured].
- **Linux:** the Wayland color management protocol says compositors [should handle untagged surfaces as sRGB](https://wayland.app/protocols/color-management-v1), but leaves it to them [docs]. Under X11, or a compositor without color management, a wide-gamut monitor oversaturates [unmeasured].

### (b) 10-bit or 16F offscreen buffers in SDR

- **In the feedback buffers: no.** It changes the presets, as measured above. 16F also doubles the bytes of each pass, and its rendering is an extension in OpenGL ES 3.0 ([`EXT_color_buffer_float`](https://registry.khronos.org/OpenGL/extensions/EXT/EXT_color_buffer_float.txt)).
- **In our internal FBO alone: useless.** libprojectM copies an 8-bit image into it, and the swapchain is 8-bit.
- **After the feedback only:** libprojectM's final composite and our FBO could be `GL_RGB10_A2`, which has the same 4 bytes per pixel and is core in OpenGL ES 3.0, with dithering in the last copy to the 8-bit swapchain. Presets would keep their look. The gain is limited to steps that the composite pass itself creates, because it still reads an 8-bit image. Without dithering there is no gain. Nobody has reported banding, and some presets add their own noise against it.

### (c) Wide gamut

Tagging the surface Display P3 needs `EGL_GL_COLORSPACE_DISPLAY_P3_EXT` ([Android guide](https://developer.android.com/training/wide-color-gamut)), which `SDL_EGL_SetAttributeCallbacks` can pass without a patch to SDL. But presets have no colors outside sRGB, so there is nothing more to show:

- Converting sRGB to P3 correctly gives the same picture for an extra shader pass, and Android's guide warns that wide-gamut mode uses more memory and GPU time.
- Skipping the conversion gives exactly the oversaturation that issue #48 wants to avoid, also in the interface.

### (d) HDR headroom

Since the feedback has to stay clamped, HDR could only be an effect: expand the highlights of the finished SDR image when presenting it. That is invented brightness, not detail the presets contain. Each platform needs different work:

| Platform | What it needs |
|---|---|
| Android | A 16F surface with an scRGB color space, conversion to linear light, and the headroom APIs of the `SurfaceView`: [`setDesiredHdrHeadroom`](https://developer.android.com/reference/android/view/SurfaceView#setDesiredHdrHeadroom(float)) from API 35, or `setExtendedRangeBrightness` from API 34. `Window.setDesiredHdrHeadroom` does not affect a `SurfaceView`, which is what SDL uses. minSdk is 28. |
| Windows | Presentation through DXGI. Microsoft says Advanced Color [relies on DXGI or the Visual Layer](https://learn.microsoft.com/en-us/windows/win32/direct3darticles/high-dynamic-range), and we present through WGL. That means a D3D11 swapchain with OpenGL interop, or another backend. |
| Linux | Wayland only: a compositor with HDR and an image description on the surface. SDL 3.2.30 reads the compositor's preferred description but never sets one [code], so we would set it ourselves or rely on EGL driver support [unmeasured]. |

It also costs:

- **Bandwidth:** a 16F swapchain is 8 bytes per pixel instead of 4, at native resolution, for our last pass and for the system's composition. That works against the adaptive resolution on phones and Fire TV.
- **Power and heat:** brighter pixels use more power on OLED, in an app that runs for hours with the screen on [unmeasured].
- **Flash safety:** triage measures flashes with the WCAG 2.2 thresholds, which are relative to a white of 1.0. An image brighter than that makes the same flash stronger, so `flashes_per_second` and `Skip flashing visuals` would no longer describe what is on screen. [ITU-R BT.1702-3](https://www.itu.int/rec/R-REC-BT.1702-3-202311-I) covers HDR as well as SDR. We would have to measure the pack again, or limit the headroom.

## Decision

1. **Spectrae stays SDR, 8-bit, sRGB on every platform.** No HDR output, no wide gamut, no setting for either.
2. **Do not raise the precision or range of the preset feedback buffers.** This also holds if a libprojectM update offers it.
3. **Keep surfaces untagged.** The platform's default for untagged content is what our content is.
4. **At most one follow-up, only if banding shows on a real screen** (measurement 4): a 10-bit final composite with dithering, as in option (b). Its scope is the libprojectM patch, `OffscreenFramebuffer`, and `GlCompositor`; it is done when the triage metrics of the pack do not move and a dark gradient looks smoother in a side-by-side photo. No issue is open for it.

## Reopening HDR

Reopen this only when an engine or preset is authored for HDR, or users ask for it. To meet issue #48, the design would then be:

- **Off by default**, and offered only while the display reports headroom. SDL reports it on Windows and Wayland (`SDL_PROP_WINDOW_HDR_ENABLED_BOOLEAN`); Android has `Display.getHdrSdrRatio()`.
- **SDR as the fallback:** if the HDR surface fails, or the headroom drops to 1, present exactly as today.
- **Highlight expansion in the last pass only**, with a low limit and a slow rise. The preset engine stays SDR.
- **The interface at SDR white:** the overlay is drawn after the expansion and never above 1.0 of SDR white, times the system's SDR white level where the color space is absolute (Windows scRGB, where 1.0 is 80 nits).
- **Never together with `Skip flashing visuals`**, until the pack is measured for HDR.
- **Android first.** Windows needs a new presentation path and its own ADR.

## Measurements still worth taking

On the reference phone (Samsung foldable, Android 17), about 15 minutes in total. Run these with a visual playing:

1. **Swapchain (1 minute).** `adb logcat -d | grep "pixel format wanted"` prints the format SDL asked for and got. Expect 1 (`RGBA_8888`) or 2 (`RGBX_8888`).
2. **Color space (2 minutes).** `adb shell dumpsys SurfaceFlinger > sf.txt`: note the format and dataspace of the `SurfaceView` layer of `io.github.bert0ns.spectrae`, and the display's active color mode. Expect 8888 with an unknown or sRGB dataspace.
3. **Saturation (5 minutes).** Take a screenshot of Spectrum bars, show it in the gallery app, and compare both by eye in the Natural and the Vivid screen mode. Expect them to match within each mode. A difference would be a bug.
4. **Banding (5 minutes).** In a dark room, watch five visuals with dark gradients at low and at full brightness. Note whether steps are visible at arm's length. This alone decides the follow-up.
5. **Capabilities (1 minute).** `adb shell dumpsys display | grep -iE "hdr|wideColor"`. Only for the record.

If a Windows HDR monitor is at hand: compare the same screenshot in Photos beside Spectrae, with HDR on and off. Power needs no measurement while the decision is not to build HDR.

## Consequences

- On HDR screens Spectrae looks like any SDR app, not brighter.
- On unmanaged wide-gamut desktops the colors stay oversaturated, as in other apps. The user can turn on Auto Color Management or the monitor's sRGB mode.
- Presets keep the look their authors saw, and triage and golden images stay valid.
- The audit found no bug in the SDR output. Measurements 2 and 3 could still show one.
