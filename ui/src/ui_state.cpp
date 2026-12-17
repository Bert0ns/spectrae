#include "ui/ui_state.hpp"

#include <algorithm>
#include <cmath>

namespace spectrae::ui {

float text_density(const Viewport& viewport) noexcept {
  constexpr float kMaxTextScale = 1.3F;
  const bool larger = !viewport.is_tv && viewport.text_scale > 1.0F; // False for NaN.
  return viewport.density_scale * (larger ? std::min(viewport.text_scale, kMaxTextScale) : 1.0F);
}

namespace {

// Narrower viewports use the dock layout, whose library and settings fill the screen.
constexpr float kWideDockMinWidthDp = 600.0F;
constexpr int kMaxCountdownSeconds = 90;

} // namespace

bool covers_visual(UiScreen screen, const Viewport& viewport) {
  if (screen == UiScreen::FirstRun) {
    return true;
  }
  if (viewport.is_tv) {
    return screen == UiScreen::Library;
  }
  const float density = viewport.density_scale > 0.0F ? viewport.density_scale : 1.0F;
  return (screen == UiScreen::Library || screen == UiScreen::Settings) &&
         static_cast<float>(viewport.width) / density < kWideDockMinWidthDp;
}

std::string_view message_text(UiMessage message, InputMode mode) {
  switch (message) {
  case UiMessage::None:
    return {};
  case UiMessage::Liked:
    return "Liked. It will come up more often";
  case UiMessage::Unliked:
    return "Removed from Liked";
  case UiMessage::Hidden:
    return "Hidden";
  case UiMessage::LikedPoolEmpty:
    return "Like a few visuals first";
  case UiMessage::MoodPoolEmpty:
    return "No visuals in this mood";
  case UiMessage::FirstRunHint:
    return mode == InputMode::Pointer ? "Click for controls" : "Tap for controls, swipe to change";
  }
  return {};
}

double message_seconds(UiMessage message) {
  switch (message) {
  case UiMessage::None:
    return 0.0;
  case UiMessage::Hidden:
    return 6.0;
  default:
    return 2.2;
  }
}

int countdown_seconds(double seconds_left) {
  const int seconds = static_cast<int>(std::ceil(seconds_left));
  return seconds > kMaxCountdownSeconds ? (seconds + 59) / 60 * 60 : seconds;
}

std::string countdown_text(int seconds) {
  return seconds > kMaxCountdownSeconds ? std::to_string(seconds / 60) + " min"
                                        : std::to_string(seconds) + " s";
}

bool OverlayAutoHide::tick(double dt_seconds, bool paused) {
  if (!paused && dt_seconds > 0.0) { // False for NaN.
    idle_seconds_ += dt_seconds;
  }
  return !paused && idle_seconds_ >= timeout_seconds_;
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
