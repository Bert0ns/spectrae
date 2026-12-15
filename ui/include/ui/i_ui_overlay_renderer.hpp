#pragma once

#include "ui/ui_state.hpp"

namespace spectrae::ui {

// Seam between a host and the overlay's look. An implementation is constructed with its own target
// (an RGBA image, a GL context, ...) and draws on top of the visualizer frame already there.
class IUiOverlayRenderer {
public:
  virtual ~IUiOverlayRenderer() = default;

  // Draws nothing when `state.overlay_visible` is false.
  virtual void render_overlay(const UiState& state, const Viewport& viewport, InputMode mode) = 0;
};

} // namespace spectrae::ui
