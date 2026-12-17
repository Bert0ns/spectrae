#pragma once

#include "ui/text.hpp"

#include <cstdint>
#include <string_view>
#include <vector>

namespace spectrae::ui {

struct PlacedGlyph {
  int index = 0;
  float x = 0.0F; // Pen position in pixels from the start of the text.
};

// The glyphs of one line of text, left to right. Empty for a non-positive or non-finite density.
[[nodiscard]] std::vector<PlacedGlyph> place_glyphs(TextStyle style, std::string_view text,
                                                    float density);

// Anti-aliased coverage of one glyph; `left` and `top` are relative to the pen on the baseline.
struct GlyphBitmap {
  int left = 0;
  int top = 0;
  int width = 0;
  int height = 0;
  std::vector<std::uint8_t> coverage;
};

// Horizontal pen positions a glyph is rasterized at, per pixel.
inline constexpr int kSubpixelSteps = 4;

// The glyph at `scale_x` x `scale_y` pixels per dp, shifted right by `subpixel` / kSubpixelSteps
// pixels. Cached per thread; the reference is valid until the next call on the same thread. Empty
// for a scale that is not positive or too large to be real.
[[nodiscard]] const GlyphBitmap& glyph_bitmap(TextStyle style, int glyph, float scale_x,
                                              float scale_y, int subpixel);

} // namespace spectrae::ui
