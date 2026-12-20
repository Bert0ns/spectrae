#include "ui/software_raster.hpp"

#include "ui/glyphs.hpp"
#include "ui/icons.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <optional>
#include <variant>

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

struct Scale {
  float x = 1.0F;
  float y = 1.0F;

  [[nodiscard]] float uniform() const noexcept {
    return std::min(x, y);
  }
  [[nodiscard]] Rect apply(const Rect& r) const noexcept {
    return {r.x * x, r.y * y, r.w * x, r.h * y};
  }
  // A hairline scaled below one pixel would almost vanish.
  [[nodiscard]] float stroke(float width) const noexcept {
    return width > 0.0F ? std::max(width * uniform(), std::min(width, 1.0F)) : 0.0F;
  }
};

bool is_finite(const Rect& r) noexcept {
  return std::isfinite(r.x) && std::isfinite(r.y) && std::isfinite(r.w) && std::isfinite(r.h);
}

// Half-open range of target pixels.
struct PixelRect {
  std::uint32_t x0 = 0;
  std::uint32_t y0 = 0;
  std::uint32_t x1 = 0;
  std::uint32_t y1 = 0;
};

// The target pixels `rect` (in target pixels) touches inside `clip` (in viewport pixels). Empty for
// a rectangle without area or with a non-finite side.
PixelRect touched_pixels(const RgbaImage& target, const Rect& rect, const std::optional<Rect>& clip,
                         Scale scale) noexcept {
  if (!is_finite(rect) || !(rect.w > 0.0F && rect.h > 0.0F)) {
    return {};
  }
  float x0 = std::max(0.0F, std::floor(rect.x));
  float y0 = std::max(0.0F, std::floor(rect.y));
  float x1 = std::min(static_cast<float>(target.width), std::ceil(rect.x + rect.w));
  float y1 = std::min(static_cast<float>(target.height), std::ceil(rect.y + rect.h));
  if (clip.has_value()) {
    const Rect c = scale.apply(*clip);
    if (!is_finite(c)) {
      return {};
    }
    x0 = std::max(x0, std::floor(c.x));
    y0 = std::max(y0, std::floor(c.y));
    x1 = std::min(x1, std::ceil(c.x + c.w));
    y1 = std::min(y1, std::ceil(c.y + c.h));
  }
  if (!(x0 < x1 && y0 < y1)) {
    return {};
  }
  return {static_cast<std::uint32_t>(x0), static_cast<std::uint32_t>(y0),
          static_cast<std::uint32_t>(x1), static_cast<std::uint32_t>(y1)};
}

// Calls `shade(x, y, center_x, center_y)` for every pixel in `area`.
template <typename Shade> void for_each_pixel(const PixelRect& area, Shade shade) {
  for (std::uint32_t y = area.y0; y < area.y1; ++y) {
    for (std::uint32_t x = area.x0; x < area.x1; ++x) {
      shade(x, y, static_cast<float>(x) + 0.5F, static_cast<float>(y) + 0.5F);
    }
  }
}

// Share of a pixel covered by a shape whose edge is `distance` away from its center, negative
// inside.
float edge_coverage(float distance) noexcept {
  return std::clamp(0.5F - distance, 0.0F, 1.0F);
}

ColorRgba with_coverage(ColorRgba color, float coverage) noexcept {
  color.a = static_cast<std::uint8_t>(std::lround(static_cast<float>(color.a) * coverage));
  return color;
}

// The color of a pixel partly covered by a fill and, next to it, by a border.
ColorRgba mix_coverage(ColorRgba fill, float fill_coverage, ColorRgba border,
                       float border_coverage) noexcept {
  const float fill_a = static_cast<float>(fill.a) * fill_coverage;
  const float border_a = static_cast<float>(border.a) * border_coverage;
  const float a = fill_a + border_a;
  if (a <= 0.0F) {
    return {0, 0, 0, 0};
  }
  const auto channel = [&](std::uint8_t f, std::uint8_t b) {
    return static_cast<std::uint8_t>(
        std::lround((static_cast<float>(f) * fill_a + static_cast<float>(b) * border_a) / a));
  };
  return {channel(fill.r, border.r), channel(fill.g, border.g), channel(fill.b, border.b),
          static_cast<std::uint8_t>(std::lround(std::min(a, 255.0F)))};
}

// Distance to the edge of a rounded rectangle.
struct RoundedRect {
  RoundedRect(const Rect& rect, float corner_radius) noexcept
      : half_w(rect.w * 0.5F), half_h(rect.h * 0.5F), cx(rect.x + half_w), cy(rect.y + half_h),
        radius(corner_radius > 0.0F ? std::min({corner_radius, half_w, half_h}) : 0.0F) {}

  [[nodiscard]] float distance(float px, float py) const noexcept {
    return rounded_box_sdf(px, py, cx, cy, half_w, half_h, radius);
  }

  float half_w;
  float half_h;
  float cx;
  float cy;
  float radius;
};

void draw(RgbaImage& target, const DrawRectCmd& cmd, Scale scale, const DrawInputs& /*inputs*/) {
  const Rect rect = scale.apply(cmd.rect);
  const RoundedRect shape(rect, cmd.corner_radius * scale.uniform());
  const float border = cmd.border_rgba.a > 0U ? scale.stroke(cmd.border_width) : 0.0F;
  for_each_pixel(touched_pixels(target, rect, cmd.clip_rect, scale),
                 [&](std::uint32_t x, std::uint32_t y, float px, float py) {
                   const float d = shape.distance(px, py);
                   if (d + border <= -0.5F) { // Most pixels: nothing but fill.
                     blend_pixel(target, x, y, cmd.fill_rgba);
                     return;
                   }
                   const float outer = edge_coverage(d);
                   const float inner = border > 0.0F ? edge_coverage(d + border) : outer;
                   blend_pixel(target, x, y,
                               mix_coverage(cmd.fill_rgba, inner, cmd.border_rgba, outer - inner));
                 });
}

// Draws text in a scaled target. Glyphs land on quarter pixels horizontally and whole pixels
// vertically, so the baseline stays crisp.
void draw(RgbaImage& target, const DrawTextCmd& cmd, Scale scale, const DrawInputs& /*inputs*/) {
  const float scale_x = scale.x;
  const float scale_y = scale.y;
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

void draw(RgbaImage& target, const DrawIconCmd& cmd, Scale scale, const DrawInputs& /*inputs*/) {
  const Rect rect = scale.apply(cmd.rect);
  const float size = std::min(rect.w, rect.h);
  if (!is_finite(rect) || !(size > 0.0F)) {
    return;
  }
  const float left = std::round(rect.x + (rect.w - size) * 0.5F);
  const float top = std::round(rect.y + (rect.h - size) * 0.5F);
  const PixelRect area = touched_pixels(target, {left, top, size, size}, cmd.clip_rect, scale);
  if (area.x0 == area.x1) {
    return;
  }
  const RgbaImage bitmap = icon_bitmap(cmd.icon, size);
  if (bitmap.rgba.empty()) {
    return;
  }
  for_each_pixel(area, [&](std::uint32_t x, std::uint32_t y, float /*px*/, float /*py*/) {
    const auto bx = static_cast<std::size_t>(static_cast<float>(x) - left);
    const auto by = static_cast<std::size_t>(static_cast<float>(y) - top);
    if (bx >= bitmap.width || by >= bitmap.height) {
      return;
    }
    const std::uint8_t* pixel = &bitmap.rgba[(by * bitmap.width + bx) * 4U];
    ColorRgba color = cmd.tint_rgba;
    if (cmd.icon == IconId::Logo) {
      color = {pixel[0], pixel[1], pixel[2], color.a};
    }
    color.a = static_cast<std::uint8_t>((std::uint32_t{pixel[3]} * color.a + 127U) / 255U);
    blend_pixel(target, x, y, color);
  });
}

// The pixels along one side of an image that one target pixel averages.
struct Span {
  float begin = 0.0F;
  float end = 0.0F;

  // Share of the span on pixel `i`.
  [[nodiscard]] float weight(std::uint32_t i) const noexcept {
    const auto pixel = static_cast<float>(i);
    return std::max(0.0F, std::min(end, pixel + 1.0F) - std::max(begin, pixel));
  }
};

// Maps one side of a target rectangle to the cropped side of an image. A span at least one image
// pixel wide averages when shrinking and interpolates linearly when enlarging.
struct Axis {
  float target_begin = 0.0F;
  float crop_begin = 0.0F;
  float image_size = 0.0F;
  float step = 1.0F; // Image pixels per target pixel.

  [[nodiscard]] Span span(float target_center) const noexcept {
    const float half = std::min(std::max(step, 1.0F), image_size) * 0.5F;
    const float center =
        std::clamp(crop_begin + (target_center - target_begin) * step, half, image_size - half);
    return {center - half, center + half};
  }
};

ColorRgba average(const RgbaImage& image, Span columns, Span rows) noexcept {
  float r = 0.0F;
  float g = 0.0F;
  float b = 0.0F;
  float a = 0.0F;
  float total = 0.0F;
  const auto x_end = std::min(image.width, static_cast<std::uint32_t>(std::ceil(columns.end)));
  const auto y_end = std::min(image.height, static_cast<std::uint32_t>(std::ceil(rows.end)));
  for (auto y = static_cast<std::uint32_t>(std::max(0.0F, rows.begin)); y < y_end; ++y) {
    for (auto x = static_cast<std::uint32_t>(std::max(0.0F, columns.begin)); x < x_end; ++x) {
      const std::uint8_t* pixel = &image.rgba[(std::size_t{y} * image.width + x) * 4U];
      const float weight = columns.weight(x) * rows.weight(y);
      const float alpha = weight * static_cast<float>(pixel[3]);
      r += alpha * static_cast<float>(pixel[0]);
      g += alpha * static_cast<float>(pixel[1]);
      b += alpha * static_cast<float>(pixel[2]);
      a += alpha;
      total += weight;
    }
  }
  if (!(a > 0.0F)) {
    return {0, 0, 0, 0};
  }
  const auto channel = [](float v) {
    return static_cast<std::uint8_t>(std::lround(std::clamp(v, 0.0F, 255.0F)));
  };
  return {channel(r / a), channel(g / a), channel(b / a), channel(a / total)};
}

void draw(RgbaImage& target, const DrawImageCmd& cmd, Scale scale, const DrawInputs& inputs) {
  const RgbaImage* image = inputs.images != nullptr ? inputs.images->find_image(cmd.key) : nullptr;
  if (image == nullptr || image->width == 0 || image->height == 0 ||
      image->rgba.size() != std::size_t{image->width} * image->height * 4U) {
    draw(target,
         DrawRectCmd{.rect = cmd.rect,
                     .clip_rect = cmd.clip_rect,
                     .fill_rgba = cmd.placeholder_rgba,
                     .border_rgba = {0, 0, 0, 0},
                     .corner_radius = cmd.corner_radius},
         scale, inputs);
    return;
  }
  const Rect rect = scale.apply(cmd.rect);
  const PixelRect area = touched_pixels(target, rect, cmd.clip_rect, scale);
  if (area.x0 == area.x1) {
    return;
  }
  const float opacity = std::clamp(cmd.opacity, 0.0F, 1.0F);
  const RoundedRect shape(rect, cmd.corner_radius * scale.uniform());
  const auto image_w = static_cast<float>(image->width);
  const auto image_h = static_cast<float>(image->height);
  // The crop has the proportions of the rectangle as laid out, so a stretched target stretches the
  // picture like everything else.
  const float fit = std::min(image_w / cmd.rect.w, image_h / cmd.rect.h);
  const float crop_w = cmd.rect.w * fit;
  const float crop_h = cmd.rect.h * fit;
  const Axis columns{rect.x, (image_w - crop_w) * 0.5F, image_w, crop_w / rect.w};
  const Axis rows{rect.y, (image_h - crop_h) * 0.5F, image_h, crop_h / rect.h};
  for_each_pixel(area, [&](std::uint32_t x, std::uint32_t y, float px, float py) {
    const float coverage = edge_coverage(shape.distance(px, py)) * opacity;
    if (coverage > 0.0F) {
      blend_pixel(target, x, y,
                  with_coverage(average(*image, columns.span(px), rows.span(py)), coverage));
    }
  });
}

void draw(RgbaImage& target, const DrawArcCmd& cmd, Scale scale, const DrawInputs& inputs) {
  const float sweep = animation_value(cmd.sweep, inputs.animation);
  const float radius = cmd.radius * scale.uniform();
  const float half_stroke = scale.stroke(cmd.stroke_width) * 0.5F;
  if (!(sweep > 0.0F) || !(radius > 0.0F) || !(half_stroke > 0.0F) ||
      !std::isfinite(cmd.start_angle)) {
    return;
  }
  const float cx = cmd.center_x * scale.x;
  const float cy = cmd.center_y * scale.y;
  const float extent = radius + half_stroke;
  const Rect bounds{cx - extent, cy - extent, 2.0F * extent, 2.0F * extent};

  const float half_sweep = sweep * std::numbers::pi_v<float>;
  const float middle_cos = std::cos(cmd.start_angle + half_sweep);
  const float middle_sin = std::sin(cmd.start_angle + half_sweep);
  const float cap_x = radius * std::cos(half_sweep);
  const float cap_y = radius * std::sin(half_sweep);
  for_each_pixel(touched_pixels(target, bounds, cmd.clip_rect, scale),
                 [&](std::uint32_t x, std::uint32_t y, float px, float py) {
                   const float dx = px - cx;
                   const float dy = py - cy;
                   float d = std::abs(std::sqrt(dx * dx + dy * dy) - radius) - half_stroke;
                   if (d >= 0.5F) {
                     return;
                   }
                   // Turned so the middle of the arc points right, and folded along that axis.
                   const float along = dx * middle_cos + dy * middle_sin;
                   const float across = std::abs(dy * middle_cos - dx * middle_sin);
                   if (sweep < 1.0F && std::atan2(across, along) > half_sweep) {
                     d = std::sqrt((along - cap_x) * (along - cap_x) +
                                   (across - cap_y) * (across - cap_y)) -
                         half_stroke;
                   }
                   blend_pixel(target, x, y, with_coverage(cmd.color_rgba, edge_coverage(d)));
                 });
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
  draw(target, cmd, Scale{}, DrawInputs{});
}

void draw_text_cmd(RgbaImage& target, const DrawTextCmd& cmd) {
  draw(target, cmd, Scale{}, DrawInputs{});
}

void rasterize_draw_list(RgbaImage& target, const DrawList& draw_list, float scale_x, float scale_y,
                         const DrawInputs& inputs) {
  if (!std::isfinite(scale_x) || !std::isfinite(scale_y) || scale_x <= 0.0F || scale_y <= 0.0F) {
    return;
  }
  const auto draw_any = [&](const DrawCmd& command) {
    std::visit([&](const auto& cmd) { draw(target, cmd, Scale{scale_x, scale_y}, inputs); },
               command);
  };
  const float reveal = animation_value(AnimationTag::Reveal, inputs.animation);
  for (const DrawCmd& command : draw_list.commands) {
    if (reveal < 1.0F && has_reveal(command)) {
      draw_any(apply_reveal(command, reveal, draw_list.slide_distance));
    } else {
      draw_any(command);
    }
  }
}

RgbaImage render_gallery_frame(const LayoutResult& layout, const AnimationValues& animation,
                               IImageProvider* images) {
  RgbaImage frame = make_test_pattern(layout.draw_list.width, layout.draw_list.height);
  rasterize_draw_list(frame, layout.draw_list, 1.0F, 1.0F,
                      {.images = images, .animation = animation});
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
  if (viewport.width == 0 || viewport.height == 0) {
    return;
  }
  inputs_.animation = animation_values(state);
  rasterize_draw_list(
      target_, draw_list, static_cast<float>(target_.width) / static_cast<float>(viewport.width),
      static_cast<float>(target_.height) / static_cast<float>(viewport.height), inputs_);
}

} // namespace spectrae::ui
