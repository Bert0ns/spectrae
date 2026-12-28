#pragma once

#include "ui/i_image_provider.hpp"
#include "ui/i_ui_overlay_renderer.hpp"
#include "ui/layout.hpp"

#include <cstdint>

namespace spectrae::ui {

[[nodiscard]] RgbaImage make_solid_image(std::uint32_t width, std::uint32_t height,
                                         ColorRgba color);

[[nodiscard]] RgbaImage make_test_pattern(std::uint32_t width, std::uint32_t height);

void draw_rect_cmd(RgbaImage& target, const DrawRectCmd& cmd);

void draw_text_cmd(RgbaImage& target, const DrawTextCmd& cmd);

// What a draw list refers to but does not hold. Without `images`, every image is missing.
struct DrawInputs {
  IImageProvider* images = nullptr;
  AnimationValues animation{};
};

// Rasterizes a draw list laid out in viewport pixels into a target scaled by `scale_x` x `scale_y`,
// e.g. a reduced-resolution overlay that the GPU stretches back over the viewport. Commands land
// where the unscaled list would after that stretch; corner radii, strokes, icons, and arcs take the
// smaller scale, and strokes stay at least one target pixel wide. Every edge is anti-aliased. Draws
// nothing for a non-positive or non-finite scale.
void rasterize_draw_list(RgbaImage& target, const DrawList& draw_list, float scale_x = 1.0F,
                         float scale_y = 1.0F, const DrawInputs& inputs = {});

// Draws the layout over `background`, a picture of its size: usually make_test_pattern(), which
// takes longer than the drawing, so callers with many layouts keep it.
[[nodiscard]] RgbaImage render_gallery_frame(RgbaImage background, const LayoutResult& layout,
                                             const AnimationValues& animation = {},
                                             IImageProvider* images = nullptr);

[[nodiscard]] RgbaImage downsample_image(const RgbaImage& src, std::uint32_t dst_width,
                                         std::uint32_t dst_height);

void blit_image(RgbaImage& dst, const RgbaImage& src, std::uint32_t dst_x, std::uint32_t dst_y);

// Rasterizes the overlay into `target` (premultiplied alpha), which must outlive the renderer. The
// layout is computed for `viewport`; a target of another size gets it scaled to fit, so hit tests
// against the viewport layout still match what the target shows once stretched over the viewport.
class SoftwareOverlayRenderer final : public IUiOverlayRenderer {
public:
  // `images`, if given, must outlive the renderer.
  explicit SoftwareOverlayRenderer(RgbaImage& target, UiTheme theme = default_dark_theme(),
                                   IImageProvider* images = nullptr)
      : target_(target), theme_(theme), inputs_{.images = images} {}

  void render_overlay(const UiState& state, const Viewport& viewport, InputMode mode) override;

private:
  RgbaImage& target_;
  UiTheme theme_;
  DrawInputs inputs_;
};

} // namespace spectrae::ui
