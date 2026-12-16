#pragma once

#include "ui/software_raster.hpp"
#include "ui/ui_state.hpp"

#include <cstdint>
#include <optional>

namespace spectrae::hosts::desktop {

// A transparent RGBA layer the overlay is rasterized into through ui::IUiOverlayRenderer, then
// uploaded and blended by the host. Re-rasterizes only when the controller revision, the size, the
// density, or the input mode changes, and the host skips it entirely while the overlay is hidden.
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
  float density_scale_ = 0.0F;
  ui::InputMode input_mode_ = ui::InputMode::Pointer;
  bool has_content_ = false;
};

} // namespace spectrae::hosts::desktop
