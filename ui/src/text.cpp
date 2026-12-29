#include "ui/text.hpp"

#include "embedded_fonts.hpp"
#include "ui/glyphs.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <span>
#include <stdexcept>
#include <tuple>
#include <utility>
#include <vector>

#define STB_TRUETYPE_IMPLEMENTATION
#include <stb_truetype.h>

namespace spectrae::ui {
namespace {

enum class Face { Regular, SemiBold, Bold, WideBold };

struct StyleSpec {
  Face face;
  float size_dp;
  float line_dp;
};

StyleSpec style_spec(TextStyle style) noexcept {
  switch (style) {
  case TextStyle::Title:
    return {Face::WideBold, 28.0F, 31.0F};
  case TextStyle::SheetTitle:
    return {Face::WideBold, 24.0F, 28.0F};
  case TextStyle::Prompt:
    return {Face::WideBold, 22.0F, 26.0F};
  case TextStyle::Section:
    return {Face::WideBold, 19.0F, 23.0F};
  case TextStyle::Name:
    return {Face::Bold, 20.0F, 24.0F};
  case TextStyle::Body:
    return {Face::SemiBold, 17.0F, 24.0F};
  case TextStyle::Paragraph:
    return {Face::Regular, 17.0F, 24.0F};
  case TextStyle::Label:
    return {Face::SemiBold, 16.0F, 20.0F};
  case TextStyle::Secondary:
    return {Face::Regular, 15.0F, 20.0F};
  case TextStyle::Caption:
    return {Face::Regular, 14.0F, 19.0F};
  case TextStyle::TvTitle:
    return {Face::WideBold, 36.0F, 42.0F};
  case TextStyle::TvName:
    return {Face::Bold, 40.0F, 46.0F};
  case TextStyle::TvAuthor:
    return {Face::Regular, 26.0F, 32.0F};
  case TextStyle::TvButton:
    return {Face::SemiBold, 26.0F, 32.0F};
  case TextStyle::TvRowTitle:
    return {Face::Bold, 28.0F, 34.0F};
  case TextStyle::TvCardName:
    return {Face::SemiBold, 22.0F, 28.0F};
  }
  return {Face::Regular, 14.0F, 19.0F};
}

// Latin-1 and Latin Extended-A: nearly all the text the app draws.
constexpr std::size_t kGlyphTableSize = 0x180;

struct Font {
  stbtt_fontinfo info{};
  std::uint32_t cache_id = 0; // Tells the fonts apart in the kerning cache; never 0.
  float units_per_em = 1.0F;
  float ascent = 0.0F;  // Font units above the baseline.
  float descent = 0.0F; // Font units below the baseline, negative.
  std::array<std::uint16_t, kGlyphTableSize> low_glyphs{}; // Indexed by code point.
};

Font load_font(std::span<const unsigned char> data, std::uint32_t cache_id) {
  Font font;
  font.cache_id = cache_id;
  if (stbtt_InitFont(&font.info, data.data(), 0) == 0) {
    throw std::logic_error("embedded font is not readable");
  }
  int ascent = 0;
  int descent = 0;
  int line_gap = 0;
  stbtt_GetFontVMetrics(&font.info, &ascent, &descent, &line_gap);
  font.units_per_em = 1.0F / stbtt_ScaleForMappingEmToPixels(&font.info, 1.0F);
  font.ascent = static_cast<float>(ascent);
  font.descent = static_cast<float>(descent);
  for (std::size_t code = 0; code < font.low_glyphs.size(); ++code) {
    font.low_glyphs[code] =
        static_cast<std::uint16_t>(stbtt_FindGlyphIndex(&font.info, static_cast<int>(code)));
  }
  return font;
}

const Font& font_for(Face face) {
  static const std::array<Font, 4> fonts{
      load_font(embedded::kArchivoRegular, 1),
      load_font(embedded::kArchivoSemiBold, 2),
      load_font(embedded::kArchivoBold, 3),
      load_font(embedded::kArchivoWideBold, 4),
  };
  return fonts[static_cast<std::size_t>(face)];
}

bool usable_scale(float scale) noexcept {
  return std::isfinite(scale) && scale > 0.0F;
}

constexpr char32_t kReplacement = 0xFFFD;

// Decodes the character at `pos` and moves past it. An invalid or cut-off sequence yields one
// U+FFFD and never swallows the byte that starts the next character.
char32_t next_char(std::string_view text, std::size_t& pos) noexcept {
  const auto lead = static_cast<unsigned char>(text[pos++]);
  if (lead < 0x80U) {
    return lead;
  }
  if (lead < 0xC2U || lead > 0xF4U) {
    return kReplacement;
  }
  const int trailing = lead < 0xE0U ? 1 : lead < 0xF0U ? 2 : 3;
  char32_t code = lead & (0x3FU >> trailing);
  // The second byte's range excludes overlong forms, surrogates, and values above U+10FFFF.
  unsigned low = lead == 0xE0U ? 0xA0U : lead == 0xF0U ? 0x90U : 0x80U;
  unsigned high = lead == 0xEDU ? 0x9FU : lead == 0xF4U ? 0x8FU : 0xBFU;
  for (int i = 0; i < trailing; ++i) {
    if (pos >= text.size()) {
      return kReplacement;
    }
    const auto byte = static_cast<unsigned char>(text[pos]);
    if (byte < low || byte > high) {
      return kReplacement;
    }
    code = (code << 6U) | (byte & 0x3FU);
    ++pos;
    low = 0x80U;
    high = 0xBFU;
  }
  return code;
}

// A screen of text has far fewer pairs than this; more only take each other's slots.
constexpr int kKerningSlotBits = 13;

// stbtt_GetGlyphKernAdvance() searches the font's GPOS table on each call, which was most of a
// layout's time (#285). Each thread remembers the pairs it asked for in a table of fixed size,
// where a new pair replaces the one in its slot.
int kern_advance(const Font& font, int previous, int glyph) {
  struct Slot {
    std::uint64_t key = 0; // 0 while empty, which no pair's key is.
    int advance = 0;
  };
  thread_local std::vector<Slot> slots(std::size_t{1} << kKerningSlotBits);
  const std::uint64_t key = (std::uint64_t{font.cache_id} << 32U) |
                            (static_cast<std::uint64_t>(previous) << 16U) |
                            static_cast<std::uint64_t>(glyph); // Glyph indices have 16 bits.
  // Fibonacci hashing: the top bits of the product are well mixed.
  Slot& slot = slots[(key * 0x9E3779B97F4A7C15ULL) >> (64 - kKerningSlotBits)];
  if (slot.key != key) {
    slot = {key, stbtt_GetGlyphKernAdvance(&font.info, previous, glyph)};
  }
  return slot.advance;
}

// Walks a line glyph by glyph. Positions stay in whole font units, so measuring, placing, and
// cutting the same text always agree.
class Pen {
public:
  explicit Pen(const Font& font) noexcept : font_(font) {}

  // Where `glyph` starts if it comes next.
  [[nodiscard]] int start_of(int glyph) const {
    return previous_ < 0 ? 0 : end_ + kern_advance(font_, previous_, glyph);
  }

  [[nodiscard]] int end_of(int glyph) const {
    int advance = 0;
    stbtt_GetGlyphHMetrics(&font_.info, glyph, &advance, nullptr);
    return start_of(glyph) + advance;
  }

  void add(int glyph) {
    end_ = end_of(glyph);
    previous_ = glyph;
  }

  [[nodiscard]] int end() const noexcept {
    return end_;
  }

private:
  const Font& font_;
  int end_ = 0;
  int previous_ = -1;
};

// Glyph 0 is the fallback box.
int glyph_index(const Font& font, char32_t code) noexcept {
  return code < font.low_glyphs.size() ? font.low_glyphs[code]
                                       : stbtt_FindGlyphIndex(&font.info, static_cast<int>(code));
}

float pixels_per_unit(const StyleSpec& spec, const Font& font, float density) noexcept {
  return spec.size_dp * density / font.units_per_em;
}

using GlyphKey = std::tuple<Face, int, float, float, int>;

// Enough for every glyph of a few screens; a window being resized would otherwise grow it forever.
constexpr std::size_t kMaxCacheBytes = std::size_t{4} * 1024U * 1024U;
constexpr float kMaxGlyphPx = 1024.0F;

} // namespace

float measure_text(TextStyle style, std::string_view text, float density) {
  if (!usable_scale(density)) {
    return 0.0F;
  }
  const StyleSpec spec = style_spec(style);
  const Font& font = font_for(spec.face);
  Pen pen(font);
  for (std::size_t pos = 0; pos < text.size();) {
    pen.add(glyph_index(font, next_char(text, pos)));
  }
  return static_cast<float>(pen.end()) * pixels_per_unit(spec, font, density);
}

float line_height(TextStyle style, float density) {
  return usable_scale(density) ? style_spec(style).line_dp * density : 0.0F;
}

float baseline(TextStyle style, float density) {
  if (!usable_scale(density)) {
    return 0.0F;
  }
  const StyleSpec spec = style_spec(style);
  const Font& font = font_for(spec.face);
  // The space the line height adds to the font's own height is split above and below, as in CSS.
  const float extra =
      spec.line_dp * density - (font.ascent - font.descent) * pixels_per_unit(spec, font, density);
  return extra * 0.5F + font.ascent * pixels_per_unit(spec, font, density);
}

std::string ellipsize(TextStyle style, std::string_view text, float max_width, float density) {
  if (measure_text(style, text, density) <= max_width) {
    return std::string(text);
  }
  const StyleSpec spec = style_spec(style);
  const Font& font = font_for(spec.face);
  const float scale = pixels_per_unit(spec, font, density);
  const int dots = glyph_index(font, U'\u2026');
  const auto fits = [&](const Pen& pen) {
    return static_cast<float>(pen.end_of(dots)) * scale <= max_width;
  };

  Pen pen(font);
  if (!fits(pen)) {
    return {};
  }
  std::size_t keep = 0;
  for (std::size_t pos = 0; pos < text.size();) {
    const char32_t code = next_char(text, pos);
    pen.add(glyph_index(font, code));
    if (static_cast<float>(pen.end()) * scale > max_width) {
      break;
    }
    if (code != U' ' && fits(pen)) {
      keep = pos;
    }
  }
  return std::string(text.substr(0, keep)) + "\xE2\x80\xA6";
}

std::vector<PlacedGlyph> place_glyphs(TextStyle style, std::string_view text, float density) {
  std::vector<PlacedGlyph> glyphs;
  if (!usable_scale(density)) {
    return glyphs;
  }
  const StyleSpec spec = style_spec(style);
  const Font& font = font_for(spec.face);
  const float scale = pixels_per_unit(spec, font, density);
  glyphs.reserve(text.size());
  Pen pen(font);
  for (std::size_t pos = 0; pos < text.size();) {
    const int glyph = glyph_index(font, next_char(text, pos));
    glyphs.push_back({glyph, static_cast<float>(pen.start_of(glyph)) * scale});
    pen.add(glyph);
  }
  return glyphs;
}

const GlyphBitmap& glyph_bitmap(TextStyle style, int glyph, float scale_x, float scale_y,
                                int subpixel) {
  static const GlyphBitmap kEmpty;
  const StyleSpec spec = style_spec(style);
  const float size_x = spec.size_dp * scale_x;
  const float size_y = spec.size_dp * scale_y;
  if (!usable_scale(size_x) || !usable_scale(size_y) || size_x > kMaxGlyphPx ||
      size_y > kMaxGlyphPx) {
    return kEmpty;
  }

  thread_local std::map<GlyphKey, GlyphBitmap> cache;
  thread_local std::size_t cache_bytes = 0;
  const GlyphKey key{spec.face, glyph, size_x, size_y, subpixel};
  if (const auto it = cache.find(key); it != cache.end()) {
    return it->second;
  }

  const Font& font = font_for(spec.face);
  const float px = size_x / font.units_per_em;
  const float py = size_y / font.units_per_em;
  const float shift = static_cast<float>(subpixel) / static_cast<float>(kSubpixelSteps);
  GlyphBitmap bitmap;
  int right = 0;
  int bottom = 0;
  stbtt_GetGlyphBitmapBoxSubpixel(&font.info, glyph, px, py, shift, 0.0F, &bitmap.left, &bitmap.top,
                                  &right, &bottom);
  bitmap.width = std::max(0, right - bitmap.left);
  bitmap.height = std::max(0, bottom - bitmap.top);
  bitmap.coverage.resize(static_cast<std::size_t>(bitmap.width) *
                         static_cast<std::size_t>(bitmap.height));
  if (!bitmap.coverage.empty()) {
    stbtt_MakeGlyphBitmapSubpixel(&font.info, bitmap.coverage.data(), bitmap.width, bitmap.height,
                                  bitmap.width, px, py, shift, 0.0F, glyph);
  }

  if (cache_bytes + bitmap.coverage.size() > kMaxCacheBytes) {
    cache.clear();
    cache_bytes = 0;
  }
  cache_bytes += bitmap.coverage.size();
  return cache.emplace(key, std::move(bitmap)).first->second;
}

} // namespace spectrae::ui
