#include "hosts/desktop/overlay_layer.hpp"

#include <algorithm>
#include <cstddef>

namespace spectrae::hosts::desktop {

bool OverlayLayer::refresh(const ui::UiState& state, const ui::Viewport& viewport,
                           std::uint64_t revision, ui::InputMode input_mode) {
  const bool resized = image_.width != viewport.width || image_.height != viewport.height;
  if (!resized && revision_ == revision && density_scale_ == viewport.density_scale &&
      input_mode_ == input_mode) {
    return false;
  }
  if (resized) {
    image_ = ui::make_solid_image(viewport.width, viewport.height, {0, 0, 0, 0});
  } else {
    std::fill(image_.rgba.begin(), image_.rgba.end(), std::uint8_t{0});
  }
  ui::SoftwareOverlayRenderer renderer(image_);
  renderer.render_overlay(state, viewport, input_mode);
  revision_ = revision;
  density_scale_ = viewport.density_scale;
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
