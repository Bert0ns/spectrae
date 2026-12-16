#include "ui/software_raster.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace spectrae::ui {
namespace {

// 5x7 ASCII bitmap font for printable ASCII 0x20 (' ') through 0x7E ('~').
// Each row stores 5 pixels in bits 4..0 (MSB = left).
// clang-format off
constexpr std::array<std::array<std::uint8_t, 7>, 95> kFont5x7{{
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}, // ' ' (0x20)
    {0x04, 0x04, 0x04, 0x04, 0x00, 0x04, 0x00}, // '!'
    {0x0A, 0x0A, 0x00, 0x00, 0x00, 0x00, 0x00}, // '"'
    {0x0A, 0x1F, 0x0A, 0x0A, 0x1F, 0x0A, 0x00}, // '#'
    {0x04, 0x0F, 0x14, 0x0E, 0x05, 0x1E, 0x04}, // '$'
    {0x18, 0x19, 0x02, 0x04, 0x08, 0x13, 0x03}, // '%'
    {0x0C, 0x12, 0x14, 0x08, 0x15, 0x12, 0x0D}, // '&'
    {0x06, 0x04, 0x08, 0x00, 0x00, 0x00, 0x00}, // '''
    {0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02}, // '('
    {0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08}, // ')'
    {0x00, 0x0A, 0x04, 0x1F, 0x04, 0x0A, 0x00}, // '*'
    {0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00}, // '+'
    {0x00, 0x00, 0x00, 0x00, 0x06, 0x04, 0x08}, // ','
    {0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00}, // '-'
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x06, 0x06}, // '.'
    {0x01, 0x01, 0x02, 0x04, 0x08, 0x10, 0x10}, // '/'
    {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}, // '0'
    {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E}, // '1'
    {0x0E, 0x11, 0x01, 0x06, 0x08, 0x10, 0x1F}, // '2'
    {0x1F, 0x02, 0x04, 0x06, 0x01, 0x11, 0x0E}, // '3'
    {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}, // '4'
    {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E}, // '5'
    {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}, // '6'
    {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}, // '7'
    {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}, // '8'
    {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C}, // '9'
    {0x00, 0x06, 0x06, 0x00, 0x06, 0x06, 0x00}, // ':'
    {0x00, 0x06, 0x06, 0x00, 0x06, 0x04, 0x08}, // ';'
    {0x02, 0x04, 0x08, 0x10, 0x08, 0x04, 0x02}, // '<'
    {0x00, 0x00, 0x1F, 0x00, 0x1F, 0x00, 0x00}, // '='
    {0x08, 0x04, 0x02, 0x01, 0x02, 0x04, 0x08}, // '>'
    {0x0E, 0x11, 0x01, 0x06, 0x04, 0x00, 0x04}, // '?'
    {0x0E, 0x11, 0x17, 0x15, 0x17, 0x10, 0x0E}, // '@'
    {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}, // 'A'
    {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E}, // 'B'
    {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E}, // 'C'
    {0x1E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1E}, // 'D'
    {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F}, // 'E'
    {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10}, // 'F'
    {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F}, // 'G'
    {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}, // 'H'
    {0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}, // 'I'
    {0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C}, // 'J'
    {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11}, // 'K'
    {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F}, // 'L'
    {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11}, // 'M'
    {0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11}, // 'N'
    {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}, // 'O'
    {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10}, // 'P'
    {0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D}, // 'Q'
    {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11}, // 'R'
    {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E}, // 'S'
    {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}, // 'T'
    {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}, // 'U'
    {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04}, // 'V'
    {0x11, 0x11, 0x11, 0x15, 0x15, 0x1B, 0x11}, // 'W'
    {0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11}, // 'X'
    {0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04}, // 'Y'
    {0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F}, // 'Z'
    {0x0E, 0x08, 0x08, 0x08, 0x08, 0x08, 0x0E}, // '['
    {0x10, 0x10, 0x08, 0x04, 0x02, 0x01, 0x01}, // '\'
    {0x0E, 0x02, 0x02, 0x02, 0x02, 0x02, 0x0E}, // ']'
    {0x04, 0x0A, 0x11, 0x00, 0x00, 0x00, 0x00}, // '^'
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1F}, // '_'
    {0x08, 0x04, 0x02, 0x00, 0x00, 0x00, 0x00}, // '`'
    {0x00, 0x00, 0x0E, 0x01, 0x0F, 0x11, 0x0F}, // 'a'
    {0x10, 0x10, 0x16, 0x19, 0x11, 0x11, 0x1E}, // 'b'
    {0x00, 0x00, 0x0E, 0x10, 0x10, 0x11, 0x0E}, // 'c'
    {0x01, 0x01, 0x0D, 0x13, 0x11, 0x11, 0x0F}, // 'd'
    {0x00, 0x00, 0x0E, 0x11, 0x1F, 0x10, 0x0E}, // 'e'
    {0x06, 0x09, 0x08, 0x1C, 0x08, 0x08, 0x08}, // 'f'
    {0x00, 0x00, 0x0F, 0x11, 0x0F, 0x01, 0x0E}, // 'g'
    {0x10, 0x10, 0x16, 0x19, 0x11, 0x11, 0x11}, // 'h'
    {0x04, 0x00, 0x0C, 0x04, 0x04, 0x04, 0x0E}, // 'i'
    {0x02, 0x00, 0x06, 0x02, 0x02, 0x12, 0x0C}, // 'j'
    {0x10, 0x10, 0x12, 0x14, 0x18, 0x14, 0x12}, // 'k'
    {0x0C, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}, // 'l'
    {0x00, 0x00, 0x1A, 0x15, 0x15, 0x11, 0x11}, // 'm'
    {0x00, 0x00, 0x16, 0x19, 0x11, 0x11, 0x11}, // 'n'
    {0x00, 0x00, 0x0E, 0x11, 0x11, 0x11, 0x0E}, // 'o'
    {0x00, 0x00, 0x1E, 0x11, 0x1E, 0x10, 0x10}, // 'p'
    {0x00, 0x00, 0x0D, 0x13, 0x0F, 0x01, 0x01}, // 'q'
    {0x00, 0x00, 0x16, 0x19, 0x10, 0x10, 0x10}, // 'r'
    {0x00, 0x00, 0x0F, 0x10, 0x0E, 0x01, 0x1E}, // 's'
    {0x08, 0x08, 0x1C, 0x08, 0x08, 0x09, 0x06}, // 't'
    {0x00, 0x00, 0x11, 0x11, 0x11, 0x13, 0x0D}, // 'u'
    {0x00, 0x00, 0x11, 0x11, 0x11, 0x0A, 0x04}, // 'v'
    {0x00, 0x00, 0x11, 0x11, 0x15, 0x15, 0x0A}, // 'w'
    {0x00, 0x00, 0x11, 0x0A, 0x04, 0x0A, 0x11}, // 'x'
    {0x00, 0x00, 0x11, 0x11, 0x0F, 0x01, 0x0E}, // 'y'
    {0x00, 0x00, 0x1F, 0x02, 0x04, 0x08, 0x1F}, // 'z'
    {0x02, 0x04, 0x04, 0x08, 0x04, 0x04, 0x02}, // '{'
    {0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}, // '|'
    {0x08, 0x04, 0x04, 0x02, 0x04, 0x04, 0x08}, // '}'
    {0x00, 0x00, 0x08, 0x15, 0x02, 0x00, 0x00}, // '~'
}};
// clang-format on

const std::array<std::uint8_t, 7>& glyph_for(char ch) noexcept {
  const auto code = static_cast<unsigned char>(ch);
  if (code < 0x20U || code > 0x7EU) {
    return kFont5x7[static_cast<std::size_t>('?' - 0x20)];
  }
  return kFont5x7[static_cast<std::size_t>(code - 0x20U)];
}

// Porter-Duff source-over into a premultiplied-alpha RGBA target. On opaque targets (dst.a == 255)
// this reduces to standard straight-alpha blending and keeps dst.a == 255; on transparent targets
// (dst.a == 0) it preserves source alpha for premultiplied GPU compositing.
void blend_pixel(RgbaImage& img, std::uint32_t x, std::uint32_t y, ColorRgba src) noexcept {
  if (x >= img.width || y >= img.height || src.a == 0U) {
    return;
  }
  const std::size_t idx = (std::size_t{y} * img.width + x) * 4U;
  if (src.a == 255U) {
    img.rgba[idx + 0] = src.r;
    img.rgba[idx + 1] = src.g;
    img.rgba[idx + 2] = src.b;
    img.rgba[idx + 3] = 255U;
    return;
  }
  const std::uint32_t a = src.a;
  const std::uint32_t inv = 255U - a;
  const std::uint32_t dst_a = img.rgba[idx + 3];
  img.rgba[idx + 0] =
      static_cast<std::uint8_t>((src.r * a + img.rgba[idx + 0] * inv + 127U) / 255U);
  img.rgba[idx + 1] =
      static_cast<std::uint8_t>((src.g * a + img.rgba[idx + 1] * inv + 127U) / 255U);
  img.rgba[idx + 2] =
      static_cast<std::uint8_t>((src.b * a + img.rgba[idx + 2] * inv + 127U) / 255U);
  img.rgba[idx + 3] = static_cast<std::uint8_t>(a + (dst_a * inv + 127U) / 255U);
}

float rounded_box_sdf(float px, float py, float cx, float cy, float half_w, float half_h,
                      float radius) noexcept {
  const float dx = std::abs(px - cx) - (half_w - radius);
  const float dy = std::abs(py - cy) - (half_h - radius);
  const float ox = std::max(dx, 0.0F);
  const float oy = std::max(dy, 0.0F);
  return std::sqrt(ox * ox + oy * oy) + std::min(std::max(dx, dy), 0.0F) - radius;
}

// One glyph cell at a fractional pixel scale: fills [x0, x1) x [y0, y1) rounded to whole pixels,
// at least one pixel each way, clipped to `clip_x1`.
// A pixel-space clip box: [x0, x1) x [y0, y1).
struct PixelClip {
  int x0 = 0;
  int y0 = 0;
  int x1 = 0;
  int y1 = 0;
};

void fill_cell(RgbaImage& img, float x0, float y0, float x1, float y1, const PixelClip& clip,
               ColorRgba color) noexcept {
  // Round and keep at least 1 px before clipping, so a cell wholly off the top or left edge stays
  // empty instead of collapsing onto row or column 0.
  const auto rx0 = static_cast<int>(std::lround(x0));
  const auto ry0 = static_cast<int>(std::lround(y0));
  const int rx1 = std::max(static_cast<int>(std::lround(x1)), rx0 + 1);
  const int ry1 = std::max(static_cast<int>(std::lround(y1)), ry0 + 1);
  const int px0 = std::max(clip.x0, rx0);
  const int py0 = std::max(clip.y0, ry0);
  const int px1 = std::min(clip.x1, rx1);
  const int py1 = std::min(clip.y1, ry1);
  for (int y = py0; y < py1; ++y) {
    for (int x = px0; x < px1; ++x) {
      blend_pixel(img, static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y), color);
    }
  }
}

void draw_text_scaled(RgbaImage& target, const DrawTextCmd& cmd, float scale_x,
                      float scale_y) noexcept {
  if (target.width == 0 || target.height == 0 || cmd.text.empty() || cmd.pixel_scale == 0U) {
    return;
  }
  const auto pixel_scale = static_cast<float>(cmd.pixel_scale);
  const float cell_w = pixel_scale * scale_x;
  const float cell_h = pixel_scale * scale_y;
  // The unscaled path snaps the text origin to a whole viewport pixel; so does this one.
  const float origin_x = std::round(cmd.x) * scale_x;
  const float origin_y = std::round(cmd.y) * scale_y;
  PixelClip clip{0, 0, static_cast<int>(target.width), static_cast<int>(target.height)};
  if (cmd.max_width > 0.0F) {
    clip.x1 = std::min(clip.x1, static_cast<int>(std::lround(
                                    (std::round(cmd.x) + std::floor(cmd.max_width)) * scale_x)));
  }
  if (cmd.clip_rect.has_value()) {
    const Rect& r = *cmd.clip_rect;
    clip.x0 = std::max(clip.x0, static_cast<int>(std::floor(r.x * scale_x)));
    clip.y0 = std::max(clip.y0, static_cast<int>(std::floor(r.y * scale_y)));
    clip.x1 = std::min(clip.x1, static_cast<int>(std::ceil((r.x + r.w) * scale_x)));
    clip.y1 = std::min(clip.y1, static_cast<int>(std::ceil((r.y + r.h) * scale_y)));
  }
  if (clip.x0 >= clip.x1 || clip.y0 >= clip.y1) {
    return;
  }

  for (std::size_t idx = 0; idx < cmd.text.size(); ++idx) {
    const float gx = origin_x + static_cast<float>(idx * kFontGlyphAdvance) * cell_w;
    if (std::lround(gx) >= clip.x1) {
      break;
    }
    const auto& bitmap = glyph_for(cmd.text[idx]);
    for (std::uint32_t row = 0; row < kFontGlyphHeight; ++row) {
      const std::uint8_t bits = bitmap[row];
      const float y0 = origin_y + static_cast<float>(row) * cell_h;
      for (std::uint32_t col = 0; col < kFontGlyphWidth; ++col) {
        if ((bits & (1U << (kFontGlyphWidth - 1U - col))) == 0U) {
          continue;
        }
        const float x0 = gx + static_cast<float>(col) * cell_w;
        fill_cell(target, x0, y0, x0 + cell_w, y0 + cell_h, clip, cmd.color_rgba);
      }
    }
  }
}

std::uint8_t clamp_u8(float v) noexcept {
  return static_cast<std::uint8_t>(std::clamp(v, 0.0F, 255.0F));
}

} // namespace

RgbaImage make_solid_image(std::uint32_t width, std::uint32_t height, ColorRgba color) {
  RgbaImage img;
  img.width = width;
  img.height = height;
  img.rgba.resize(std::size_t{width} * height * 4U);
  for (std::size_t i = 0; i < std::size_t{width} * height; ++i) {
    img.rgba[i * 4U + 0] = color.r;
    img.rgba[i * 4U + 1] = color.g;
    img.rgba[i * 4U + 2] = color.b;
    img.rgba[i * 4U + 3] = color.a;
  }
  return img;
}

RgbaImage make_test_pattern(std::uint32_t width, std::uint32_t height) {
  RgbaImage img;
  img.width = width;
  img.height = height;
  img.rgba.resize(std::size_t{width} * height * 4U);
  if (width == 0 || height == 0) {
    return img;
  }

  const float wf = static_cast<float>(width);
  const float hf = static_cast<float>(height);
  const float cx = wf * 0.5F;
  const float cy = hf * 0.5F;
  const float min_dim = std::min(wf, hf);

  for (std::uint32_t y = 0; y < height; ++y) {
    const float ny = static_cast<float>(y) / hf;
    for (std::uint32_t x = 0; x < width; ++x) {
      const float nx = static_cast<float>(x) / wf;

      // Subtle deep cosmic backdrop gradient.
      float r = 10.0F + 14.0F * (1.0F - ny) + 10.0F * nx;
      float g = 14.0F + 22.0F * std::sin(ny * 3.14159F);
      float b = 30.0F + 46.0F * ny + 18.0F * (1.0F - nx);

      // Concentric geometric rings centered on screen.
      const float dx = static_cast<float>(x) - cx;
      const float dy = static_cast<float>(y) - cy;
      const float dist = std::sqrt(dx * dx + dy * dy);
      const float norm_dist = dist / (min_dim * 0.5F);
      const float ring = std::pow(std::max(0.0F, std::cos(norm_dist * 18.0F)), 8.0F);
      const float radial_fade = std::exp(-norm_dist * 0.9F);
      r += 26.0F * ring * radial_fade;
      g += 72.0F * ring * radial_fade;
      b += 110.0F * ring * radial_fade;

      // Frozen spectrum bars across the middle band.
      const int num_bars = 24;
      const float bar_pos = nx * static_cast<float>(num_bars);
      const int bar_idx = std::clamp(static_cast<int>(bar_pos), 0, num_bars - 1);
      const float bar_frac = bar_pos - static_cast<float>(bar_idx);
      if (bar_frac > 0.18F && bar_frac < 0.82F) {
        const float sym =
            1.0F -
            std::abs((static_cast<float>(bar_idx) + 0.5F) / static_cast<float>(num_bars) - 0.5F) *
                1.6F;
        const float amp =
            0.14F + 0.22F * std::max(0.0F, sym) *
                        (0.65F + 0.35F * std::cos(static_cast<float>(bar_idx) * 1.3F));
        if (std::abs(ny - 0.52F) < amp) {
          const float v = 1.0F - std::abs(ny - 0.52F) / amp;
          r += 42.0F * v;
          g += 115.0F * v;
          b += 140.0F * v;
        }
      }

      // Subtle diagonal calibration grid every 64px.
      if ((x % 64U == 0U) || (y % 64U == 0U)) {
        r += 8.0F;
        g += 12.0F;
        b += 18.0F;
      }

      const std::size_t idx = (std::size_t{y} * width + x) * 4U;
      img.rgba[idx + 0] = clamp_u8(r);
      img.rgba[idx + 1] = clamp_u8(g);
      img.rgba[idx + 2] = clamp_u8(b);
      img.rgba[idx + 3] = 255U;
    }
  }
  return img;
}

void draw_rect_cmd(RgbaImage& target, const DrawRectCmd& cmd) {
  if (target.width == 0 || target.height == 0 || cmd.rect.w <= 0.0F || cmd.rect.h <= 0.0F) {
    return;
  }

  int x0 = std::max(0, static_cast<int>(std::floor(cmd.rect.x)));
  int y0 = std::max(0, static_cast<int>(std::floor(cmd.rect.y)));
  int x1 = std::min(static_cast<int>(target.width),
                    static_cast<int>(std::ceil(cmd.rect.x + cmd.rect.w)));
  int y1 = std::min(static_cast<int>(target.height),
                    static_cast<int>(std::ceil(cmd.rect.y + cmd.rect.h)));
  if (cmd.clip_rect.has_value()) {
    const Rect& clip = *cmd.clip_rect;
    x0 = std::max(x0, static_cast<int>(std::floor(clip.x)));
    y0 = std::max(y0, static_cast<int>(std::floor(clip.y)));
    x1 = std::min(x1, static_cast<int>(std::ceil(clip.x + clip.w)));
    y1 = std::min(y1, static_cast<int>(std::ceil(clip.y + clip.h)));
  }
  if (x0 >= x1 || y0 >= y1) {
    return;
  }

  const float half_w = cmd.rect.w * 0.5F;
  const float half_h = cmd.rect.h * 0.5F;
  const float cx = cmd.rect.x + half_w;
  const float cy = cmd.rect.y + half_h;
  const float radius = std::clamp(cmd.corner_radius, 0.0F, std::min(half_w, half_h));
  const float bw = std::max(0.0F, cmd.border_width);

  for (int y = y0; y < y1; ++y) {
    const float py = static_cast<float>(y) + 0.5F;
    for (int x = x0; x < x1; ++x) {
      const float px = static_cast<float>(x) + 0.5F;
      const float d = rounded_box_sdf(px, py, cx, cy, half_w, half_h, radius);
      if (d > 0.0F) {
        continue;
      }
      if (cmd.is_focus_ring) {
        if (d >= -bw) {
          blend_pixel(target, static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y),
                      cmd.border_rgba);
        }
      } else if (bw > 0.0F && cmd.border_rgba.a > 0U && d >= -bw) {
        blend_pixel(target, static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y),
                    cmd.border_rgba);
      } else if (cmd.fill_rgba.a > 0U) {
        blend_pixel(target, static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y),
                    cmd.fill_rgba);
      }
    }
  }
}

void draw_text_cmd(RgbaImage& target, const DrawTextCmd& cmd) {
  if (target.width == 0 || target.height == 0 || cmd.text.empty() || cmd.pixel_scale == 0U) {
    return;
  }

  const std::uint32_t scale = cmd.pixel_scale;
  const int start_x = static_cast<int>(std::lround(cmd.x));
  const int start_y = static_cast<int>(std::lround(cmd.y));
  const int max_x = cmd.max_width > 0.0F ? start_x + static_cast<int>(std::floor(cmd.max_width))
                                         : static_cast<int>(target.width);
  int clip_x0 = 0;
  int clip_y0 = 0;
  int clip_x1 = std::min(static_cast<int>(target.width), max_x);
  int clip_y1 = static_cast<int>(target.height);
  if (cmd.clip_rect.has_value()) {
    const Rect& clip = *cmd.clip_rect;
    clip_x0 = std::max(clip_x0, static_cast<int>(std::floor(clip.x)));
    clip_y0 = std::max(clip_y0, static_cast<int>(std::floor(clip.y)));
    clip_x1 = std::min(clip_x1, static_cast<int>(std::ceil(clip.x + clip.w)));
    clip_y1 = std::min(clip_y1, static_cast<int>(std::ceil(clip.y + clip.h)));
  }
  if (clip_x0 >= clip_x1 || clip_y0 >= clip_y1) {
    return;
  }

  for (std::size_t idx = 0; idx < cmd.text.size(); ++idx) {
    const int gx = start_x + static_cast<int>(idx * kFontGlyphAdvance * scale);
    if (gx >= clip_x1) {
      break;
    }
    const auto& bitmap = glyph_for(cmd.text[idx]);
    for (std::uint32_t row = 0; row < kFontGlyphHeight; ++row) {
      const std::uint8_t bits = bitmap[row];
      for (std::uint32_t col = 0; col < kFontGlyphWidth; ++col) {
        if ((bits & (1U << (kFontGlyphWidth - 1U - col))) == 0U) {
          continue;
        }
        for (std::uint32_t sy = 0; sy < scale; ++sy) {
          const int py = start_y + static_cast<int>(row * scale + sy);
          if (py < clip_y0 || py >= clip_y1) {
            continue;
          }
          for (std::uint32_t sx = 0; sx < scale; ++sx) {
            const int px = gx + static_cast<int>(col * scale + sx);
            if (px < clip_x0 || px >= clip_x1) {
              continue;
            }
            blend_pixel(target, static_cast<std::uint32_t>(px), static_cast<std::uint32_t>(py),
                        cmd.color_rgba);
          }
        }
      }
    }
  }
}

void rasterize_draw_list(RgbaImage& target, const DrawList& draw_list) {
  for (const DrawRectCmd& rect_cmd : draw_list.rects) {
    draw_rect_cmd(target, rect_cmd);
  }
  for (const DrawTextCmd& text_cmd : draw_list.texts) {
    draw_text_cmd(target, text_cmd);
  }
}

void rasterize_draw_list(RgbaImage& target, const DrawList& draw_list, float scale_x,
                         float scale_y) {
  if (scale_x == 1.0F && scale_y == 1.0F) {
    rasterize_draw_list(target, draw_list);
    return;
  }
  if (!std::isfinite(scale_x) || !std::isfinite(scale_y) || scale_x <= 0.0F || scale_y <= 0.0F) {
    return;
  }
  const float scale = std::min(scale_x, scale_y);
  for (const DrawRectCmd& cmd : draw_list.rects) {
    DrawRectCmd scaled = cmd;
    scaled.rect = {cmd.rect.x * scale_x, cmd.rect.y * scale_y, cmd.rect.w * scale_x,
                   cmd.rect.h * scale_y};
    if (cmd.clip_rect.has_value()) {
      const Rect& clip = *cmd.clip_rect;
      scaled.clip_rect =
          Rect{clip.x * scale_x, clip.y * scale_y, clip.w * scale_x, clip.h * scale_y};
    }
    scaled.corner_radius = cmd.corner_radius * scale;
    if (cmd.border_width > 0.0F) {
      // A hairline scaled below one pixel would fall between pixel centers and vanish.
      scaled.border_width = std::max(cmd.border_width * scale, std::min(cmd.border_width, 1.0F));
    }
    draw_rect_cmd(target, scaled);
  }
  for (const DrawTextCmd& cmd : draw_list.texts) {
    draw_text_scaled(target, cmd, scale_x, scale_y);
  }
}

RgbaImage render_gallery_frame(const LayoutResult& layout) {
  RgbaImage frame = make_test_pattern(layout.draw_list.width, layout.draw_list.height);
  rasterize_draw_list(frame, layout.draw_list);
  return frame;
}

RgbaImage downsample_image(const RgbaImage& src, std::uint32_t dst_width,
                           std::uint32_t dst_height) {
  RgbaImage dst = make_solid_image(dst_width, dst_height, {0, 0, 0, 255});
  if (src.width == 0 || src.height == 0 || dst_width == 0 || dst_height == 0 ||
      src.rgba.size() != std::size_t{src.width} * src.height * 4U) {
    return dst;
  }

  for (std::uint32_t dy = 0; dy < dst_height; ++dy) {
    const std::uint32_t sy0 =
        static_cast<std::uint32_t>((std::uint64_t{dy} * src.height) / dst_height);
    const std::uint32_t sy1 = std::max(
        sy0 + 1U, static_cast<std::uint32_t>((std::uint64_t{dy + 1U} * src.height) / dst_height));
    const std::uint32_t y_end = std::min(sy1, src.height);
    for (std::uint32_t dx = 0; dx < dst_width; ++dx) {
      const std::uint32_t sx0 =
          static_cast<std::uint32_t>((std::uint64_t{dx} * src.width) / dst_width);
      const std::uint32_t sx1 = std::max(
          sx0 + 1U, static_cast<std::uint32_t>((std::uint64_t{dx + 1U} * src.width) / dst_width));
      const std::uint32_t x_end = std::min(sx1, src.width);

      std::uint64_t sum_r = 0;
      std::uint64_t sum_g = 0;
      std::uint64_t sum_b = 0;
      std::uint64_t count = 0;
      for (std::uint32_t sy = sy0; sy < y_end; ++sy) {
        for (std::uint32_t sx = sx0; sx < x_end; ++sx) {
          const std::size_t sidx = (std::size_t{sy} * src.width + sx) * 4U;
          sum_r += src.rgba[sidx + 0];
          sum_g += src.rgba[sidx + 1];
          sum_b += src.rgba[sidx + 2];
          ++count;
        }
      }
      const std::size_t didx = (std::size_t{dy} * dst_width + dx) * 4U;
      if (count > 0) {
        dst.rgba[didx + 0] = static_cast<std::uint8_t>(sum_r / count);
        dst.rgba[didx + 1] = static_cast<std::uint8_t>(sum_g / count);
        dst.rgba[didx + 2] = static_cast<std::uint8_t>(sum_b / count);
      }
      dst.rgba[didx + 3] = 255U;
    }
  }
  return dst;
}

void blit_image(RgbaImage& dst, const RgbaImage& src, std::uint32_t dst_x, std::uint32_t dst_y) {
  if (src.width == 0 || src.height == 0 || dst.width == 0 || dst.height == 0) {
    return;
  }
  for (std::uint32_t sy = 0; sy < src.height; ++sy) {
    const std::uint32_t dy = dst_y + sy;
    if (dy >= dst.height) {
      break;
    }
    for (std::uint32_t sx = 0; sx < src.width; ++sx) {
      const std::uint32_t dx = dst_x + sx;
      if (dx >= dst.width) {
        break;
      }
      const std::size_t sidx = (std::size_t{sy} * src.width + sx) * 4U;
      const std::size_t didx = (std::size_t{dy} * dst.width + dx) * 4U;
      dst.rgba[didx + 0] = src.rgba[sidx + 0];
      dst.rgba[didx + 1] = src.rgba[sidx + 1];
      dst.rgba[didx + 2] = src.rgba[sidx + 2];
      dst.rgba[didx + 3] = src.rgba[sidx + 3];
    }
  }
}

void SoftwareOverlayRenderer::render_overlay(const UiState& state, const Viewport& viewport,
                                             InputMode mode) {
  const DrawList draw_list = compute_layout(state, viewport, mode, theme_).draw_list;
  if (viewport.width == 0 || viewport.height == 0 ||
      (target_.width == viewport.width && target_.height == viewport.height)) {
    rasterize_draw_list(target_, draw_list);
    return;
  }
  rasterize_draw_list(target_, draw_list,
                      static_cast<float>(target_.width) / static_cast<float>(viewport.width),
                      static_cast<float>(target_.height) / static_cast<float>(viewport.height));
}

} // namespace spectrae::ui
