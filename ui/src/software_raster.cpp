#include "ui/software_raster.hpp"

#include "glyphs.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace spectrae::ui {
namespace {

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

// Draws a text command whose coordinates are in viewport pixels into a target scaled by `scale_x` x
// `scale_y`. Glyphs land on quarter pixels horizontally and whole pixels vertically, so the
// baseline stays crisp.
void draw_text_scaled(RgbaImage& target, const DrawTextCmd& cmd, float scale_x, float scale_y) {
  if (!std::isfinite(cmd.x) || !std::isfinite(cmd.y)) {
    return;
  }
  float clip_x0 = 0.0F;
  float clip_y0 = 0.0F;
  auto clip_x1 = static_cast<float>(target.width);
  auto clip_y1 = static_cast<float>(target.height);
  if (cmd.max_width > 0.0F) {
    clip_x1 = std::min(clip_x1, std::ceil((cmd.x + cmd.max_width) * scale_x));
  }
  if (cmd.clip_rect.has_value()) {
    const Rect& r = *cmd.clip_rect;
    clip_x0 = std::max(clip_x0, std::floor(r.x * scale_x));
    clip_y0 = std::max(clip_y0, std::floor(r.y * scale_y));
    clip_x1 = std::min(clip_x1, std::ceil((r.x + r.w) * scale_x));
    clip_y1 = std::min(clip_y1, std::ceil((r.y + r.h) * scale_y));
  }

  const float base_y = std::round((cmd.y + baseline(cmd.style, cmd.density)) * scale_y);
  for (const PlacedGlyph& glyph : place_glyphs(cmd.style, cmd.text, cmd.density)) {
    const float pen_x =
        std::round((cmd.x + glyph.x) * scale_x * static_cast<float>(kSubpixelSteps)) /
        static_cast<float>(kSubpixelSteps);
    if (!std::isfinite(pen_x)) {
      break;
    }
    const float whole_x = std::floor(pen_x);
    const auto subpixel = static_cast<int>((pen_x - whole_x) * static_cast<float>(kSubpixelSteps));
    const GlyphBitmap& bitmap = glyph_bitmap(cmd.style, glyph.index, cmd.density * scale_x,
                                             cmd.density * scale_y, subpixel);
    const float left = whole_x + static_cast<float>(bitmap.left);
    const float top = base_y + static_cast<float>(bitmap.top);
    // Clipping in float keeps far off-screen positions out of the integer conversions below.
    const float x0 = std::max(left, clip_x0);
    const float y0 = std::max(top, clip_y0);
    const float x1 = std::min(left + static_cast<float>(bitmap.width), clip_x1);
    const float y1 = std::min(top + static_cast<float>(bitmap.height), clip_y1);
    if (!(x0 < x1 && y0 < y1)) {
      continue;
    }
    for (auto y = static_cast<std::uint32_t>(y0); y < static_cast<std::uint32_t>(y1); ++y) {
      const auto row = static_cast<std::size_t>(static_cast<float>(y) - top) *
                       static_cast<std::size_t>(bitmap.width);
      for (auto x = static_cast<std::uint32_t>(x0); x < static_cast<std::uint32_t>(x1); ++x) {
        const std::uint32_t coverage =
            bitmap.coverage[row + static_cast<std::size_t>(static_cast<float>(x) - left)];
        ColorRgba color = cmd.color_rgba;
        color.a = static_cast<std::uint8_t>((coverage * color.a + 127U) / 255U);
        blend_pixel(target, x, y, color);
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
  draw_text_scaled(target, cmd, 1.0F, 1.0F);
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
