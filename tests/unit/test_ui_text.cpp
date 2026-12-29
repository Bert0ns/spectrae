#include "ui/glyphs.hpp"
#include "ui/software_raster.hpp"
#include "ui/text.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <stb_truetype.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <limits>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace spectrae {
namespace {

using Catch::Approx;
using ui::TextStyle;

// Byte escapes, not \u: MSVC encodes those in the local code page.
constexpr std::string_view kEllipsis = "\xE2\x80\xA6";

constexpr TextStyle kAllStyles[] = {
    TextStyle::Title,     TextStyle::SheetTitle, TextStyle::Prompt,     TextStyle::Section,
    TextStyle::Name,      TextStyle::Body,       TextStyle::Paragraph,  TextStyle::Label,
    TextStyle::Secondary, TextStyle::Caption,    TextStyle::TvName,     TextStyle::TvAuthor,
    TextStyle::TvButton,  TextStyle::TvRowTitle, TextStyle::TvCardName, TextStyle::TvTitle,
};

ui::RgbaImage draw(std::string_view text, TextStyle style = TextStyle::Label, float scale = 1.0F) {
  ui::RgbaImage img = ui::make_solid_image(200, 60, {0, 0, 0, 0});
  ui::DrawList list;
  list.commands.push_back(ui::DrawTextCmd{.text = std::string(text),
                                          .x = 10.0F,
                                          .y = 10.0F,
                                          .color_rgba = {255, 255, 255, 255},
                                          .style = style});
  ui::rasterize_draw_list(img, list, scale, scale);
  return img;
}

struct Ink {
  std::uint32_t x0 = std::numeric_limits<std::uint32_t>::max();
  std::uint32_t y0 = std::numeric_limits<std::uint32_t>::max();
  std::uint32_t x1 = 0; // Exclusive.
  std::uint32_t y1 = 0;
  std::size_t partial = 0; // Pixels that are neither empty nor solid.
  std::size_t total = 0;
};

Ink ink_of(const ui::RgbaImage& img) {
  Ink ink;
  for (std::uint32_t y = 0; y < img.height; ++y) {
    for (std::uint32_t x = 0; x < img.width; ++x) {
      const std::uint8_t a = img.rgba[(std::size_t{y} * img.width + x) * 4U + 3U];
      if (a == 0U) {
        continue;
      }
      ink.x0 = std::min(ink.x0, x);
      ink.y0 = std::min(ink.y0, y);
      ink.x1 = std::max(ink.x1, x + 1U);
      ink.y1 = std::max(ink.y1, y + 1U);
      ink.partial += a < 255U ? 1U : 0U;
      ink.total += a;
    }
  }
  return ink;
}

// Advances in the fonts' 1000 units per em, read from assets/fonts/ with fonttools.
TEST_CASE("Text width is the sum of the font's advances", "[ui][text]") {
  CHECK(ui::measure_text(TextStyle::Caption, "H", 1.0F) == Approx(14.0F * 0.736F));
  CHECK(ui::measure_text(TextStyle::Label, "H", 1.0F) == Approx(16.0F * 0.732F));
  CHECK(ui::measure_text(TextStyle::Name, "H", 1.0F) == Approx(20.0F * 0.754F));
  CHECK(ui::measure_text(TextStyle::Title, "H", 1.0F) == Approx(28.0F * 0.886F));
  CHECK(ui::measure_text(TextStyle::TvName, "H", 1.5F) == Approx(60.0F * 0.754F));

  CHECK(ui::measure_text(TextStyle::Label, "Hin", 1.0F) ==
        Approx(16.0F * (0.732F + 0.252F + 0.584F)));
  CHECK(ui::measure_text(TextStyle::Label, "Hin", 2.625F) ==
        Approx(2.625F * ui::measure_text(TextStyle::Label, "Hin", 1.0F)));
}

TEST_CASE("Text width includes kerning", "[ui][text]") {
  const float apart = ui::measure_text(TextStyle::Caption, "A", 1.0F) +
                      ui::measure_text(TextStyle::Caption, "V", 1.0F);
  CHECK(ui::measure_text(TextStyle::Caption, "AV", 1.0F) < apart);
  // Widths from HarfBuzz for the same font files.
  CHECK(ui::measure_text(TextStyle::Caption, "AV", 1.0F) == Approx(14.0F * 1.302F));
  CHECK(ui::measure_text(TextStyle::Caption, "Ty.", 1.0F) == Approx(14.0F * 1.232F));
  CHECK(ui::measure_text(TextStyle::Label, "Geiss - Cosmic Plasma", 1.0F) ==
        Approx(16.0F * 10.578F));
}

TEST_CASE("Accented characters measure and draw as one real glyph", "[ui][text][raster]") {
  CHECK(ui::measure_text(TextStyle::Label, "\xC3\xA9", 1.0F) == Approx(16.0F * 0.561F));
  CHECK(ui::measure_text(TextStyle::Label, "\xC5\x81", 1.0F) == Approx(16.0F * 0.570F));

  const ui::RgbaImage box = draw("\xF0\x9F\x98\x80");
  for (const std::string_view accented :
       {"\xC3\xA9", "\xC5\x81", "\xC5\x99", "\xC3\x9F", "\xE2\x80\x99"}) {
    INFO(accented);
    CHECK(draw(accented).rgba != box.rgba);
  }
  // The accent sits above the plain letter.
  CHECK(ink_of(draw("\xC3\xA9")).y0 < ink_of(draw("e")).y0);
}

TEST_CASE("Empty text and unusable densities measure zero", "[ui][text]") {
  const float inf = std::numeric_limits<float>::infinity();
  const float nan = std::numeric_limits<float>::quiet_NaN();
  CHECK(ui::measure_text(TextStyle::Label, "", 1.0F) == 0.0F);
  for (const float bad : {0.0F, -1.0F, inf, nan}) {
    CHECK(ui::measure_text(TextStyle::Label, "Hin", bad) == 0.0F);
    CHECK(ui::line_height(TextStyle::Label, bad) == 0.0F);
    CHECK(ui::baseline(TextStyle::Label, bad) == 0.0F);
  }
}

TEST_CASE("Every style has a line that holds its baseline", "[ui][text]") {
  CHECK(ui::line_height(TextStyle::Title, 1.0F) == 31.0F);
  CHECK(ui::line_height(TextStyle::Label, 2.0F) == 40.0F);
  for (const TextStyle style : kAllStyles) {
    INFO(static_cast<int>(style));
    const float line = ui::line_height(style, 1.0F);
    const float base = ui::baseline(style, 1.0F);
    CHECK(base > line * 0.5F);
    CHECK(base < line);
    CHECK(ui::measure_text(style, "Hin", 1.0F) > 0.0F);
  }
}

TEST_CASE("Missing characters and invalid UTF-8 become fallback boxes", "[ui][text][raster]") {
  const float box = ui::measure_text(TextStyle::Label, "\xEF\xBF\xBD", 1.0F);
  REQUIRE(box > 0.0F);
  CHECK(ui::measure_text(TextStyle::Label, "\xF0\x9F\x98\x80", 1.0F) == Approx(box));
  CHECK(draw("\xF0\x9F\x98\x80").rgba == draw("\xEF\xBF\xBD").rgba);
  CHECK(ink_of(draw("\xF0\x9F\x98\x80")).total > 0U);

  struct Case {
    std::string_view bytes;
    int boxes;
  };
  const Case cases[] = {
      {"\x80", 1},             // Lone continuation byte.
      {"\xFF\xFE", 2},         // Never valid.
      {"\xC0\xAF", 2},         // Overlong.
      {"\xC3", 1},             // Cut off at the end.
      {"\xE2\x80", 1},         // Cut off after two of three bytes.
      {"\xF0\x9F\x98", 1},     // Cut off after three of four bytes.
      {"\xED\xA0\x80", 3},     // Surrogate.
      {"\xF4\x90\x80\x80", 4}, // Above U+10FFFF.
  };
  for (const Case& c : cases) {
    INFO("case " << (&c - cases));
    CHECK(ui::measure_text(TextStyle::Label, c.bytes, 1.0F) ==
          Approx(static_cast<float>(c.boxes) * box));
    CHECK(ink_of(draw(c.bytes)).total > 0U);
  }
  // A broken sequence does not swallow the character after it.
  CHECK(draw("\xE2\x80H").rgba == draw("\xEF\xBF\xBDH").rgba);
}

TEST_CASE("ellipsize keeps text that fits and cuts text that does not", "[ui][text]") {
  const std::string name = "Geiss - Cosmic Plasma";
  const float full = ui::measure_text(TextStyle::Name, name, 1.0F);
  CHECK(ui::ellipsize(TextStyle::Name, name, full, 1.0F) == name);
  CHECK(ui::ellipsize(TextStyle::Name, "", 0.0F, 1.0F).empty());

  const std::string cut = ui::ellipsize(TextStyle::Name, name, full - 1.0F, 1.0F);
  CHECK(cut.ends_with(kEllipsis));
  CHECK(name.starts_with(cut.substr(0, cut.size() - kEllipsis.size())));
  CHECK(cut.size() > name.size() / 2U);

  const float dots = ui::measure_text(TextStyle::Name, kEllipsis, 1.0F);
  CHECK(ui::ellipsize(TextStyle::Name, name, dots, 1.0F) == kEllipsis);
  CHECK(ui::ellipsize(TextStyle::Name, name, dots - 0.1F, 1.0F).empty());
  CHECK(ui::ellipsize(TextStyle::Name, name, -5.0F, 1.0F).empty());

  // No space is left hanging before the ellipsis.
  const float word = ui::measure_text(TextStyle::Name, "Geiss " + std::string(kEllipsis), 1.0F);
  CHECK(ui::ellipsize(TextStyle::Name, name, word, 1.0F) == "Geiss" + std::string(kEllipsis));
}

TEST_CASE("ellipsize never exceeds the limit or splits a character", "[ui][text]") {
  const std::string_view texts[] = {
      "Rovastar & Geiss - Hyperkaleidoscope (Glow Mix)",
      "\xC5\x81\xC3\xB3"
      "d\xC5\xBA \xE2\x80\x93 \xC5\xBCywio\xC5\x82 \xC3\xA9\xC3\xA8\xC3\xAA AVAVAV",
      "\xF0\x9F\x98\x80\xF0\x9F\x98\x80 AV \xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E To. Ty.",
      "bad \xE2\x80 bytes \xF0\x9F\x98",
  };
  for (const std::string_view text : texts) {
    for (const TextStyle style : {TextStyle::Title, TextStyle::Label, TextStyle::Caption}) {
      for (const float density : {1.0F, 1.5F, 2.625F}) {
        const float full = ui::measure_text(style, text, density);
        for (float limit = 0.0F; limit < full + 2.0F; limit += 1.7F) {
          const std::string out = ui::ellipsize(style, text, limit, density);
          INFO("limit " << limit << " of " << full << ": " << out);
          REQUIRE(ui::measure_text(style, out, density) <= limit);
          if (out.empty() || out == text) {
            continue;
          }
          REQUIRE(out.ends_with(kEllipsis));
          const std::size_t keep = out.size() - kEllipsis.size();
          REQUIRE(text.substr(0, keep) == std::string_view(out).substr(0, keep));
          // The next byte of the source starts a character.
          const auto next = static_cast<unsigned char>(text[keep]);
          REQUIRE((next & 0xC0U) != 0x80U);
        }
      }
    }
  }
}

TEST_CASE("Glyphs are anti-aliased and sit where the metrics say", "[ui][text][raster]") {
  const Ink ink = ink_of(draw("Hin", TextStyle::TvName));
  CHECK(ink.partial > 0U);
  const float width = ui::measure_text(TextStyle::TvName, "Hin", 1.0F);
  CHECK(static_cast<float>(ink.x0) >= 10.0F);
  CHECK(static_cast<float>(ink.x1) <= 10.0F + width + 1.0F);
  CHECK(static_cast<float>(ink.x1 - ink.x0) > width * 0.85F);
  // None of these letters goes below the baseline.
  CHECK(static_cast<float>(ink.y1) ==
        Approx(10.0F + ui::baseline(TextStyle::TvName, 1.0F)).margin(1.0));
}

TEST_CASE("Text scales to any fraction without gaps", "[ui][text][raster]") {
  const Ink full = ink_of(draw("Hin", TextStyle::TvName));
  for (const float scale : {0.4693F, 0.75F, 1.3F}) {
    INFO(scale);
    const Ink ink = ink_of(draw("Hin", TextStyle::TvName, scale));
    CHECK(static_cast<float>(ink.x0) == Approx(static_cast<float>(full.x0) * scale).margin(1.5));
    CHECK(static_cast<float>(ink.x1) == Approx(static_cast<float>(full.x1) * scale).margin(1.5));
    CHECK(static_cast<float>(ink.y0) == Approx(static_cast<float>(full.y0) * scale).margin(1.5));
    CHECK(static_cast<float>(ink.y1) == Approx(static_cast<float>(full.y1) * scale).margin(1.5));
    // Coverage shrinks with the area: nothing is dropped or doubled.
    CHECK(static_cast<float>(ink.total) ==
          Approx(static_cast<float>(full.total) * scale * scale).epsilon(0.03));
  }
}

std::string utf8(char32_t code) {
  std::string out;
  if (code < 0x80U) {
    out += static_cast<char>(code);
  } else if (code < 0x800U) {
    out += static_cast<char>(0xC0U | (code >> 6U));
    out += static_cast<char>(0x80U | (code & 0x3FU));
  } else {
    out += static_cast<char>(0xE0U | (code >> 12U));
    out += static_cast<char>(0x80U | ((code >> 6U) & 0x3FU));
    out += static_cast<char>(0x80U | (code & 0x3FU));
  }
  return out;
}

// Every character of the fonts' ranges, and one that they lack.
std::vector<char32_t> font_characters() {
  std::vector<char32_t> codes;
  for (char32_t code = 0x20; code < 0x180; ++code) {
    if (code < 0x7F || code >= 0xA0) {
      codes.push_back(code);
    }
  }
  for (const char32_t code : {0x2013, 0x2014, 0x2018, 0x2019, 0x201C, 0x201D, 0x2026, 0x65E5}) {
    codes.push_back(code);
  }
  return codes;
}

TEST_CASE("Cached metrics equal the font's own, for every pair of characters", "[ui][text]") {
  struct FaceCase {
    const char* file;
    TextStyle style;
    float size_dp;
  };
  const std::vector<char32_t> codes = font_characters();
  for (const FaceCase& face : {FaceCase{"Archivo-Regular.ttf", TextStyle::Caption, 14.0F},
                               FaceCase{"Archivo-SemiBold.ttf", TextStyle::Label, 16.0F},
                               FaceCase{"Archivo-Bold.ttf", TextStyle::Name, 20.0F},
                               FaceCase{"Archivo-WideBold.ttf", TextStyle::Title, 28.0F}}) {
    INFO(face.file);
    std::ifstream file(std::string(SPECTRAE_UI_FONT_DIR) + "/" + face.file, std::ios::binary);
    const std::vector<char> bytes{std::istreambuf_iterator<char>(file), {}};
    REQUIRE_FALSE(bytes.empty());
    stbtt_fontinfo info{};
    REQUIRE(stbtt_InitFont(&info, reinterpret_cast<const unsigned char*>(bytes.data()), 0) != 0);
    const float density = 2.625F;
    const float scale =
        face.size_dp * density / (1.0F / stbtt_ScaleForMappingEmToPixels(&info, 1.0F));

    // The pairs far outnumber the cache's slots, so most of them replace another one. The second
    // round finds the table full of other pairs.
    for (int round = 0; round < 2; ++round) {
      for (const char32_t first : codes) {
        std::string text;
        std::vector<ui::PlacedGlyph> expected;
        int end = 0;
        int previous = -1;
        const auto add = [&](char32_t code) {
          text += utf8(code);
          const int glyph = stbtt_FindGlyphIndex(&info, static_cast<int>(code));
          if (previous >= 0) {
            end += stbtt_GetGlyphKernAdvance(&info, previous, glyph);
          }
          expected.push_back({glyph, static_cast<float>(end) * scale});
          int advance = 0;
          stbtt_GetGlyphHMetrics(&info, glyph, &advance, nullptr);
          end += advance;
          previous = glyph;
        };
        for (const char32_t second : codes) {
          add(first);
          add(second);
        }
        const std::vector<ui::PlacedGlyph> placed = ui::place_glyphs(face.style, text, density);
        REQUIRE(placed.size() == expected.size());
        for (std::size_t i = 0; i < placed.size(); ++i) {
          REQUIRE(placed[i].index == expected[i].index);
          REQUIRE(placed[i].x == expected[i].x);
        }
        REQUIRE(ui::measure_text(face.style, text, density) == static_cast<float>(end) * scale);
      }
    }
  }
}

TEST_CASE("Widths and cuts do not depend on what a thread measured before", "[ui][text]") {
  const std::string name = "Rovastar & Geiss - AVAVAV To. Ty. \xC5\x81\xC3\xB3"
                           "d\xC5\xBA \xE2\x80\x93 Glow Mix";
  const auto results = [&] {
    std::vector<std::string> out;
    for (const TextStyle style : kAllStyles) {
      const float full = ui::measure_text(style, name, 1.5F);
      out.push_back(std::to_string(full));
      for (float limit = 0.0F; limit < full + 2.0F; limit += 7.3F) {
        out.push_back(ui::ellipsize(style, name, limit, 1.5F));
      }
    }
    return out;
  };
  const std::vector<std::string> first = results();
  CHECK(results() == first);
  // A new thread starts with an empty cache of its own.
  std::vector<std::string> elsewhere;
  std::thread other([&] { elsewhere = results(); });
  CHECK(results() == first);
  other.join();
  CHECK(elsewhere == first);
}

TEST_CASE("The same text always draws the same pixels", "[ui][text][raster]") {
  const std::string text = "\xC5\x81\xC3\xB3"
                           "d\xC5\xBA AV 60 fps";
  const ui::RgbaImage first = draw(text, TextStyle::Name, 0.83F);
  // Enough other sizes to evict the cached glyphs.
  for (int i = 0; i < 400; ++i) {
    ui::RgbaImage sink = ui::make_solid_image(64, 64, {0, 0, 0, 0});
    ui::draw_text_cmd(sink, {.text = "HWM@\xC5\x92",
                             .color_rgba = {255, 255, 255, 255},
                             .style = TextStyle::TvName,
                             .density = 1.0F + static_cast<float>(i) * 0.05F});
  }
  CHECK(draw(text, TextStyle::Name, 0.83F).rgba == first.rgba);
  CHECK(ui::measure_text(TextStyle::Name, text, 1.3F) ==
        ui::measure_text(TextStyle::Name, text, 1.3F));
}

TEST_CASE("Unusable positions and sizes draw nothing", "[ui][text][raster]") {
  const float inf = std::numeric_limits<float>::infinity();
  const float nan = std::numeric_limits<float>::quiet_NaN();
  ui::RgbaImage img = ui::make_solid_image(40, 40, {0, 0, 0, 0});
  for (const float bad : {inf, -inf, nan, 1e30F, -1e30F}) {
    ui::draw_text_cmd(img, {.text = "H", .x = bad, .color_rgba = {255, 255, 255, 255}});
    ui::draw_text_cmd(img, {.text = "H", .y = bad, .color_rgba = {255, 255, 255, 255}});
    ui::draw_text_cmd(img, {.text = "H", .color_rgba = {255, 255, 255, 255}, .density = bad});
  }
  ui::draw_text_cmd(img, {.text = "H", .color_rgba = {255, 255, 255, 255}, .density = 0.0F});
  CHECK(ink_of(img).total == 0U);
}

} // namespace
} // namespace spectrae
