#include "ui/ui_state.hpp"

#include <algorithm>

namespace spectrae::ui {

float text_density(const Viewport& viewport) noexcept {
  constexpr float kMaxTextScale = 1.3F;
  const bool larger = !viewport.is_tv && viewport.text_scale > 1.0F; // False for NaN.
  return viewport.density_scale * (larger ? std::min(viewport.text_scale, kMaxTextScale) : 1.0F);
}

OverlayAutoHide::OverlayAutoHide(double timeout_seconds)
    : timeout_seconds_(timeout_seconds >= 0.0 ? timeout_seconds : kDefaultTimeoutSeconds) {}

void OverlayAutoHide::on_user_activity() {
  visible_ = true;
  idle_seconds_ = 0.0;
}

void OverlayAutoHide::hide_now() {
  visible_ = false;
  pinned_ = false;
  idle_seconds_ = 0.0;
}

void OverlayAutoHide::toggle() {
  if (visible_) {
    hide_now();
  } else {
    on_user_activity();
  }
}

void OverlayAutoHide::set_pinned(bool pinned) {
  pinned_ = pinned;
  if (pinned_) {
    visible_ = true;
  }
  idle_seconds_ = 0.0;
}

void OverlayAutoHide::toggle_pinned() {
  set_pinned(!pinned_);
}

void OverlayAutoHide::tick(double dt_seconds, bool preset_drawer_open) {
  if (!visible_) {
    return;
  }
  if (pinned_ || preset_drawer_open) {
    idle_seconds_ = 0.0;
    return;
  }
  if (dt_seconds > 0.0) { // False for NaN.
    idle_seconds_ += dt_seconds;
  }
  if (idle_seconds_ >= timeout_seconds_) {
    hide_now();
  }
}

Viewport desktop_viewport() {
  return Viewport{
      .name = "desktop",
      .width = 1280,
      .height = 720,
      .density_scale = 1.0F,
      .is_tv = false,
  };
}

Viewport mobile_viewport() {
  return Viewport{
      .name = "mobile",
      .width = 1080,
      .height = 2400,
      .density_scale = 3.0F,
      .is_tv = false,
  };
}

Viewport tv_viewport() {
  return Viewport{
      .name = "tv",
      .width = 1920,
      .height = 1080,
      .density_scale = 1.5F,
      .is_tv = true,
  };
}

std::array<Viewport, 3> default_viewports() {
  return {desktop_viewport(), mobile_viewport(), tv_viewport()};
}

InputMode default_input_mode(const Viewport& viewport) {
  if (viewport.is_tv) {
    return InputMode::DPad;
  }
  if (viewport.name == "mobile" || viewport.width < viewport.height) {
    return InputMode::Touch;
  }
  return InputMode::Pointer;
}

} // namespace spectrae::ui
