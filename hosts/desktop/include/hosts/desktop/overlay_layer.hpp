#pragma once

#include "ui/software_raster.hpp"
#include "ui/ui_state.hpp"

#include <cstdint>
#include <optional>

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

// A transparent RGBA layer the overlay is rasterized into through ui::IUiOverlayRenderer, then
// uploaded and blended by the host. The layout is always computed for the full viewport, so hit
// tests keep matching it; only the raster may be smaller (see overlay_raster_size). Re-rasterizes
// only when the controller revision, the size, the density, the text scale, or the input mode
// changes, and the host skips it entirely while the overlay is hidden.
class OverlayLayer {
public:
  // Returns true when the pixels changed and must be re-uploaded.
  bool refresh(const ui::UiState& state, const ui::Viewport& viewport, std::uint64_t revision,
               ui::InputMode input_mode = ui::InputMode::Pointer);

  [[nodiscard]] const ui::RgbaImage& image() const {
    return image_;
  }
  // True if any pixel is not fully transparent.
  [[nodiscard]] bool has_content() const {
    return has_content_;
  }

private:
  ui::RgbaImage image_;
  std::optional<std::uint64_t> revision_;
  std::uint32_t viewport_width_ = 0;
  std::uint32_t viewport_height_ = 0;
  float density_scale_ = 0.0F;
  float text_scale_ = 0.0F;
  ui::InputMode input_mode_ = ui::InputMode::Pointer;
  bool has_content_ = false;
};

} // namespace spectrae::hosts::desktop
