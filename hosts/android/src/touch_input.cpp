#include "hosts/android/touch_input.hpp"

#include <algorithm>
#include <cmath>

namespace spectrae::hosts::android {

Gesture classify_stroke(TouchPoint down, TouchPoint up, double duration_seconds, float density,
                        const GestureThresholds& thresholds) {
  const float scale = (std::isfinite(density) && density > 0.0F) ? density : 1.0F;
  const float dx = up.x - down.x;
  const float dy = up.y - down.y;
  if (!std::isfinite(dx) || !std::isfinite(dy) || !std::isfinite(duration_seconds) ||
      duration_seconds < 0.0) {
    return Gesture::None;
  }
  const float distance = std::hypot(dx, dy);
  if (distance <= thresholds.tap_slop_dp * scale) {
    return duration_seconds <= thresholds.tap_max_seconds ? Gesture::Tap : Gesture::None;
  }
  if (duration_seconds > thresholds.swipe_max_seconds ||
      std::abs(dx) < thresholds.swipe_min_dp * scale ||
      std::abs(dx) < std::abs(dy) * thresholds.swipe_axis_ratio) {
    return Gesture::None;
  }
  return dx < 0.0F ? Gesture::SwipeLeft : Gesture::SwipeRight;
}

void TouchTracker::down(std::uint64_t finger, TouchPoint point, std::uint64_t timestamp_ns,
                        bool started_in_drawer) {
  ++fingers_down_;
  if (fingers_down_ == 1) {
    finger_ = finger;
    start_ = point;
    last_ = point;
    start_ns_ = timestamp_ns;
    cancelled_ = false;
    started_in_drawer_ = started_in_drawer;
    dragging_drawer_ = false;
  } else {
    cancelled_ = true;
    dragging_drawer_ = false;
  }
}

float TouchTracker::motion(std::uint64_t finger, TouchPoint point, float density,
                           const GestureThresholds& thresholds) {
  if (cancelled_ || finger_ != finger || !started_in_drawer_) {
    return 0.0F;
  }
  if (!std::isfinite(point.x) || !std::isfinite(point.y)) {
    return 0.0F;
  }
  const float scale = (std::isfinite(density) && density > 0.0F) ? density : 1.0F;
  if (!dragging_drawer_) {
    const float total_dx = point.x - start_.x;
    const float total_dy = point.y - start_.y;
    const float slop_px = thresholds.drawer_drag_slop_dp * scale;
    if (std::abs(total_dy) < slop_px || std::abs(total_dy) < std::abs(total_dx)) {
      return 0.0F;
    }
    dragging_drawer_ = true;
    last_ = point;
    return -total_dy;
  }
  const float dy = point.y - last_.y;
  last_ = point;
  return -dy;
}

std::optional<Gesture> TouchTracker::up(std::uint64_t finger, TouchPoint point,
                                        std::uint64_t timestamp_ns, float density) {
  fingers_down_ = std::max(0, fingers_down_ - 1);
  if (finger_ != finger) {
    return std::nullopt;
  }
  const bool was_dragging_drawer = dragging_drawer_;
  finger_.reset();
  started_in_drawer_ = false;
  dragging_drawer_ = false;
  if (cancelled_ || was_dragging_drawer) {
    return Gesture::None;
  }
  const std::uint64_t elapsed_ns = timestamp_ns >= start_ns_ ? timestamp_ns - start_ns_ : 0U;
  return classify_stroke(start_, point, static_cast<double>(elapsed_ns) * 1e-9, density);
}

void TouchTracker::cancel() {
  finger_.reset();
  fingers_down_ = 0;
  cancelled_ = false;
  started_in_drawer_ = false;
  dragging_drawer_ = false;
}

desktop::HostRequest apply_gesture(desktop::DesktopController& controller, Gesture gesture,
                                   TouchPoint at) {
  switch (gesture) {
  case Gesture::Tap:
    return controller.handle_pointer_click(at.x, at.y);
  case Gesture::SwipeLeft:
    return controller.dispatch(ui::UiAction::NextPreset);
  case Gesture::SwipeRight:
    return controller.dispatch(ui::UiAction::PrevPreset);
  case Gesture::None:
    break;
  }
  return desktop::HostRequest::None;
}

} // namespace spectrae::hosts::android
