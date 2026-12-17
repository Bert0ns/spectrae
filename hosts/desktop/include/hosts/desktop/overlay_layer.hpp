#pragma once

#include "ui/draw_list.hpp"
#include "ui/i_image_provider.hpp"
#include "ui/ui_state.hpp"

#include <cstdint>
#include <optional>
#include <tuple>
#include <utility>

namespace spectrae::hosts::desktop {

// Long edge, in pixels, above which a high-density overlay is rasterized at reduced resolution.
inline constexpr std::uint32_t kOverlayRasterMaxEdge = 1024;

struct OverlayRasterSize {
  std::uint32_t width = 0;
  std::uint32_t height = 0;
};

// Size of the overlay raster for `viewport`. A viewport at density <= 1 or with a long edge within
// kOverlayRasterMaxEdge is rasterized as is. Otherwise both sides shrink by
// max(1 / density, kOverlayRasterMaxEdge / long edge): never below one pixel per dp, so text stays
// legible, and the GPU stretches the result back over the viewport.
[[nodiscard]] OverlayRasterSize overlay_raster_size(const ui::Viewport& viewport);

// Redrawing the ring uploads the whole image on this path, so it moves only a few times per second.
inline constexpr int kOverlayRingStepsPerSecond = 4;

// The step the ring of `state` is at; it changes kOverlayRingStepsPerSecond times per second.
[[nodiscard]] int overlay_ring_step(const ui::UiState& state);

// The overlay as a transparent RGBA image (premultiplied alpha), for hosts without a GL context;
// the others use GlOverlayRenderer. The layout is always computed for the full viewport, so hit
// tests keep matching it; only the raster may be smaller (see overlay_raster_size). It is drawn
// again only when the controller revision, the viewport, or the input mode changes, while a panel
// slides, and once per overlay_ring_step() while a ring is shown. The host skips it entirely while
// the overlay is hidden.
class OverlayLayer {
public:
  // Returns true when the pixels changed and must be re-uploaded.
  bool refresh(const ui::UiState& state, const ui::Viewport& viewport, std::uint64_t revision,
               ui::InputMode input_mode = ui::InputMode::Pointer);

  [[nodiscard]] const ui::RgbaImage& image() const {
    return image_;
  }

private:
  ui::RgbaImage image_;
  std::optional<std::tuple<std::uint64_t, ui::Viewport, ui::InputMode>> layout_key_;
  ui::DrawList draw_list_;
  bool has_ring_ = false;
  bool has_reveal_ = false;
  std::pair<int, float> drawn_; // Ring step and reveal.
};

} // namespace spectrae::hosts::desktop
