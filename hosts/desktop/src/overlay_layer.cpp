#include "hosts/desktop/overlay_layer.hpp"

#include "ui/layout.hpp"
#include "ui/software_raster.hpp"

#include <algorithm>
#include <cmath>
#include <variant>
#include <vector>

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

int overlay_ring_step(const ui::UiState& state) {
  const float progress =
      ui::animation_value(ui::AnimationTag::ChangeProgress, ui::animation_values(state));
  return static_cast<int>(progress *
                          static_cast<float>(state.interval_seconds * kOverlayRingStepsPerSecond));
}

bool OverlayLayer::refresh(const ui::UiState& state, const ui::Viewport& viewport,
                           std::uint64_t revision, ui::InputMode input_mode) {
  std::tuple key{revision, viewport, input_mode};
  const bool new_layout = layout_key_ != key;
  if (new_layout) {
    draw_list_ = ui::compute_layout(state, viewport, input_mode).draw_list;
    const std::vector<ui::DrawCmd>& commands = draw_list_.commands;
    has_ring_ = std::any_of(commands.begin(), commands.end(), [](const ui::DrawCmd& command) {
      return std::holds_alternative<ui::DrawArcCmd>(command);
    });
    has_reveal_ = std::any_of(commands.begin(), commands.end(), ui::has_reveal);
    layout_key_ = std::move(key);
  }

  const ui::AnimationValues animation = ui::animation_values(state);
  const std::pair drawn{has_ring_ ? overlay_ring_step(state) : 0,
                        has_reveal_ ? ui::animation_value(ui::AnimationTag::Reveal, animation)
                                    : 1.0F};
  if (!new_layout && drawn == drawn_) {
    return false;
  }
  drawn_ = drawn;

  const OverlayRasterSize size = overlay_raster_size(viewport);
  image_ = ui::make_solid_image(size.width, size.height, {0, 0, 0, 0});
  if (size.width > 0 && size.height > 0) {
    ui::rasterize_draw_list(image_, draw_list_,
                            static_cast<float>(size.width) / static_cast<float>(viewport.width),
                            static_cast<float>(size.height) / static_cast<float>(viewport.height),
                            {.images = nullptr, .animation = animation});
  }
  return true;
}

} // namespace spectrae::hosts::desktop
