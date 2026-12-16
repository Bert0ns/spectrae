#pragma once

#include "ui/i_ui_overlay_renderer.hpp"
#include "ui/layout.hpp"

#include <cstdint>
#include <string_view>
#include <vector>

namespace spectrae::ui {

struct RgbaImage {
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::vector<std::uint8_t> rgba;
};

[[nodiscard]] RgbaImage make_solid_image(std::uint32_t width, std::uint32_t height,
                                         ColorRgba color);

[[nodiscard]] RgbaImage make_test_pattern(std::uint32_t width, std::uint32_t height);

void draw_rect_cmd(RgbaImage& target, const DrawRectCmd& cmd);

void draw_text_cmd(RgbaImage& target, const DrawTextCmd& cmd);

void rasterize_draw_list(RgbaImage& target, const DrawList& draw_list);

// Rasterizes a draw list laid out in viewport pixels into a target scaled by `scale_x` x `scale_y`,
// e.g. a reduced-resolution overlay that the GPU stretches back over the viewport. Rects and text
// land where the unscaled list would after that stretch; borders stay at least one target pixel.
// Draws nothing for a non-positive or non-finite scale.
void rasterize_draw_list(RgbaImage& target, const DrawList& draw_list, float scale_x,
                         float scale_y);

[[nodiscard]] RgbaImage render_gallery_frame(const LayoutResult& layout);

[[nodiscard]] RgbaImage downsample_image(const RgbaImage& src, std::uint32_t dst_width,
                                         std::uint32_t dst_height);

void blit_image(RgbaImage& dst, const RgbaImage& src, std::uint32_t dst_x, std::uint32_t dst_y);

// Rasterizes the overlay into `target`, which must outlive the renderer. The layout is computed for
// `viewport`; a target of another size gets it scaled to fit, so hit tests against the viewport
// layout still match what the target shows once stretched over the viewport.
class SoftwareOverlayRenderer final : public IUiOverlayRenderer {
public:
  explicit SoftwareOverlayRenderer(RgbaImage& target, UiTheme theme = default_dark_theme())
      : target_(target), theme_(theme) {}

  void render_overlay(const UiState& state, const Viewport& viewport, InputMode mode) override;

private:
  RgbaImage& target_;
  UiTheme theme_;
};

} // namespace spectrae::ui
