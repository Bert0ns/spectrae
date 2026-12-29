#pragma once

#include <cstdint>

namespace spectrae::ui {

struct ColorRgba {
  std::uint8_t r = 0;
  std::uint8_t g = 0;
  std::uint8_t b = 0;
  std::uint8_t a = 255;

  bool operator==(const ColorRgba&) const = default;
};

// The theme table in docs/ui/spec.md. Panels are flat: no borders, blur, gradients, or shadows.
struct UiTheme {
  ColorRgba pane{12, 10, 15, 219};                   // Panels and labels over the visual.
  ColorRgba solid{17, 15, 21, 255};                  // Library, settings, sheets.
  ColorRgba raised{255, 255, 255, 31};               // Buttons and chips on a panel.
  ColorRgba hover{255, 255, 255, 51};                // A button under the pointer.
  ColorRgba line{255, 255, 255, 41};                 // Dividers.
  ColorRgba ink{255, 255, 255, 255};                 // Text, icons, focus fill.
  ColorRgba ink_secondary{255, 255, 255, 194};       // Second line of text.
  ColorRgba ink_on_light{17, 15, 21, 255};           // Text on the focus fill.
  ColorRgba ink_on_light_secondary{17, 15, 21, 194}; // Second line of text on it.
  ColorRgba raised_on_light{17, 15, 21, 150};        // Switch and slider tracks on it.
  ColorRgba accent{255, 122, 26, 255};               // Selected or on, time to the next change.
  ColorRgba ink_on_accent{23, 10, 0, 255};           // Text on `accent`.
  ColorRgba accent_text{255, 154, 77, 255};          // "Undo".

  // Corner radii in dp: the controls per layout, then what appears in every layout.
  float radius_dock = 30.0F; // Dock and wide dock.
  float radius_bar = 26.0F;
  float radius_tv = 36.0F;
  float radius_panel = 26.0F; // Right panels and messages.
  float radius_card = 14.0F;

  // Width in dp of the `accent` outline around what is selected or on.
  float on_outline_width = 3.0F;

  // Outline around the focused widget in dp, `focus_ring_gap` outside its edge.
  float focus_ring_width = 2.5F;
  float focus_ring_gap = 2.0F;
};

[[nodiscard]] inline UiTheme default_dark_theme() {
  return UiTheme{};
}

} // namespace spectrae::ui
