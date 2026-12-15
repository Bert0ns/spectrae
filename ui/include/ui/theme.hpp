#pragma once

#include <cstdint>

namespace spectrae::ui {

struct ColorRgba {
  std::uint8_t r = 0;
  std::uint8_t g = 0;
  std::uint8_t b = 0;
  std::uint8_t a = 255;
};

// Visual style of the overlay. The defaults are the dark theme; a skin overrides what it needs.
struct UiTheme {
  ColorRgba panel_bg{15, 23, 42, 236};
  ColorRgba card_bg{30, 41, 59, 240};
  ColorRgba card_border{71, 85, 105, 255};
  ColorRgba text_primary{248, 250, 252, 255};
  ColorRgba text_secondary{226, 232, 240, 255};
  ColorRgba accent_primary{56, 189, 248, 255};
  ColorRgba accent_warning{251, 191, 36, 255};
  ColorRgba accent_favorite{251, 113, 133, 255};
  ColorRgba danger_bg{153, 27, 27, 245};
  ColorRgba danger_border{248, 113, 113, 255};
  ColorRgba dark_text{15, 23, 42, 255};
  ColorRgba focus_ring{56, 189, 248, 255};

  // Corner radius in pixels per form factor.
  float corner_radius_desktop = 8.0F;
  float corner_radius_tv = 12.0F;
  float corner_radius_portrait = 16.0F;

  // Stroke widths in pixels. `border_width_hidpi` applies from density 2.0, and the focus ring is
  // `focus_ring_width` per density unit, never thinner than `focus_ring_min_width`.
  float border_width = 1.5F;
  float border_width_hidpi = 2.0F;
  float focus_ring_width = 2.5F;
  float focus_ring_min_width = 3.0F;
};

[[nodiscard]] inline UiTheme default_dark_theme() {
  return UiTheme{};
}

} // namespace spectrae::ui
