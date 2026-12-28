#pragma once

#include "ui/layout.hpp"
#include "ui/ui_state.hpp"

namespace spectrae::ui {

// Seam between a host and the overlay's look. An implementation is constructed with its own target
// (an RGBA image, a GL context, ...) and draws on top of the visualizer frame already there.
class IUiOverlayRenderer {
public:
  virtual ~IUiOverlayRenderer() = default;

  // `layout` is the one of `state`, which only adds the values of the animations. Draws nothing
  // when `state.has_content()` is false.
  virtual void render_overlay(const UiState& state, const LayoutResult& layout) = 0;
};

} // namespace spectrae::ui
