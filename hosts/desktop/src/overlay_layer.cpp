#include "hosts/desktop/overlay_layer.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace spectrae::hosts::desktop {

OverlayRasterSize overlay_raster_size(const ui::Viewport& viewport) {
  const std::uint32_t long_edge = std::max(viewport.width, viewport.height);
  const float density = viewport.density_scale;
  if (viewport.width == 0 || viewport.height == 0 || long_edge <= kOverlayRasterMaxEdge ||
      !std::isfinite(density) || density <= 1.0F) {
    return {viewport.width, viewport.height};
  }
  const float scale = std::max(1.0F / density, static_cast<float>(kOverlayRasterMaxEdge) /
                                                   static_cast<float>(long_edge));
  const auto shrink = [scale](std::uint32_t side) {
    return std::max<std::uint32_t>(
        1U, static_cast<std::uint32_t>(std::lround(static_cast<float>(side) * scale)));
  };
  return {shrink(viewport.width), shrink(viewport.height)};
}

bool OverlayLayer::refresh(const ui::UiState& state, const ui::Viewport& viewport,
                           std::uint64_t revision, ui::InputMode input_mode) {
  const OverlayRasterSize size = overlay_raster_size(viewport);
  const bool resized = image_.width != size.width || image_.height != size.height;
  if (!resized && revision_ == revision && viewport_width_ == viewport.width &&
      viewport_height_ == viewport.height && density_scale_ == viewport.density_scale &&
      text_scale_ == viewport.text_scale && input_mode_ == input_mode) {
    return false;
  }
  if (resized) {
    image_ = ui::make_solid_image(size.width, size.height, {0, 0, 0, 0});
  } else {
    std::fill(image_.rgba.begin(), image_.rgba.end(), std::uint8_t{0});
  }
  ui::SoftwareOverlayRenderer renderer(image_);
  renderer.render_overlay(state, viewport, input_mode);
  revision_ = revision;
  viewport_width_ = viewport.width;
  viewport_height_ = viewport.height;
  density_scale_ = viewport.density_scale;
  text_scale_ = viewport.text_scale;
  input_mode_ = input_mode;

  has_content_ = false;
  for (std::size_t i = 3; i < image_.rgba.size(); i += 4) {
    if (image_.rgba[i] != 0U) {
      has_content_ = true;
      break;
    }
  }
  return true;
}

} // namespace spectrae::hosts::desktop
