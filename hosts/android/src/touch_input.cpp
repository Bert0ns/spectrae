#include "hosts/android/touch_input.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace spectrae::hosts::android {
namespace {

float density_or_one(float density) {
  return (std::isfinite(density) && density > 0.0F) ? density : 1.0F;
}

double seconds_between(std::uint64_t from_ns, std::uint64_t to_ns) {
  return to_ns >= from_ns ? static_cast<double>(to_ns - from_ns) * 1e-9 : 0.0;
}

// The single tap on the bare visual: it has no position, since what was bare may not be any more.
void toggle_controls(desktop::DesktopController& controller) {
  if (!ui::is_sheet(controller.state().screen)) {
    controller.dispatch(ui::UiAction::ToggleOverlay);
  }
}

} // namespace

Gesture classify_stroke(TouchPoint down, TouchPoint up, double duration_seconds, float density,
                        const GestureThresholds& thresholds) {
  const float scale = density_or_one(density);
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
  if (duration_seconds > thresholds.swipe_max_seconds) {
    return Gesture::None;
  }
  const float min_px = thresholds.swipe_min_dp * scale;
  if (std::abs(dx) >= min_px && std::abs(dx) >= std::abs(dy) * thresholds.swipe_axis_ratio) {
    return dx < 0.0F ? Gesture::SwipeLeft : Gesture::SwipeRight;
  }
  if (-dy >= min_px && -dy >= std::abs(dx) * thresholds.swipe_axis_ratio) {
    return Gesture::SwipeUp;
  }
  return Gesture::None;
}

ui::Insets layout_insets(ui::Insets safe_area, const std::optional<EdgeInsets>& bars_and_cutout) {
  if (bars_and_cutout) {
    safe_area.left = bars_and_cutout->left;
    safe_area.right = bars_and_cutout->right;
  }
  return safe_area;
}

bool in_system_gesture_area(TouchPoint at, std::uint32_t width, std::uint32_t height,
                            const EdgeInsets& insets, float density,
                            const GestureThresholds& thresholds) {
  const float min_px = thresholds.system_edge_min_dp * density_or_one(density);
  return at.x < std::max(insets.left, min_px) || at.y < std::max(insets.top, min_px) ||
         at.x > static_cast<float>(width) - std::max(insets.right, min_px) ||
         at.y > static_cast<float>(height) - std::max(insets.bottom, min_px);
}

void TouchTracker::down(std::uint64_t finger, TouchPoint point, std::uint64_t timestamp_ns,
                        TouchTarget target, float density, bool from_system_edge,
                        const GestureThresholds& thresholds) {
  ++fingers_down_;
  if (fingers_down_ != 1) {
    cancelled_ = true;
    dragging_drawer_ = false;
    release_held_tap();
    return;
  }
  finger_ = finger;
  start_ = point;
  last_ = point;
  start_ns_ = timestamp_ns;
  target_ = target;
  cancelled_ = false;
  from_system_edge_ = from_system_edge;
  second_tap_ = false;
  dragging_drawer_ = false;
  if (!held_) {
    return;
  }
  if (target == TouchTarget::Panel || target == TouchTarget::Drawer) {
    // The held tap was beside these controls and would hide them before this press lands.
    held_.reset();
  } else if (target == TouchTarget::Visual &&
             seconds_between(held_->up_ns, timestamp_ns) <= thresholds.double_tap_seconds &&
             std::hypot(point.x - held_->at.x, point.y - held_->at.y) <=
                 thresholds.double_tap_slop_dp * density_or_one(density)) {
    second_tap_ = true;
  } else {
    release_held_tap();
  }
}

float TouchTracker::motion(std::uint64_t finger, TouchPoint point, float density,
                           const GestureThresholds& thresholds) {
  if (cancelled_ || finger_ != finger || target_ != TouchTarget::Drawer) {
    return 0.0F;
  }
  if (!std::isfinite(point.x) || !std::isfinite(point.y)) {
    return 0.0F;
  }
  const float scale = density_or_one(density);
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
  const bool scrolled_or_cancelled = cancelled_ || dragging_drawer_;
  finger_.reset();
  dragging_drawer_ = false;
  const Gesture gesture =
      scrolled_or_cancelled
          ? Gesture::None
          : classify_stroke(start_, point, seconds_between(start_ns_, timestamp_ns), density);
  if (std::exchange(second_tap_, false)) {
    if (gesture == Gesture::Tap) {
      held_.reset();
      return Gesture::DoubleTap;
    }
    release_held_tap();
  }
  if (gesture == Gesture::Tap && target_ == TouchTarget::Visual) {
    held_ = HeldTap{point, timestamp_ns};
    return Gesture::None;
  }
  const bool swipe = gesture == Gesture::SwipeLeft || gesture == Gesture::SwipeRight ||
                     gesture == Gesture::SwipeUp;
  if (swipe &&
      (from_system_edge_ || target_ == TouchTarget::Panel || target_ == TouchTarget::Drawer)) {
    return Gesture::None;
  }
  return gesture;
}

bool TouchTracker::take_single_tap(std::uint64_t now_ns, const GestureThresholds& thresholds) {
  if (!held_ || (!held_->due && (second_tap_ || seconds_between(held_->up_ns, now_ns) <=
                                                    thresholds.double_tap_seconds))) {
    return false;
  }
  held_.reset();
  return true;
}

void TouchTracker::release_held_tap() {
  second_tap_ = false;
  if (held_) {
    held_->due = true;
  }
}

void TouchTracker::cancel() {
  finger_.reset();
  held_.reset();
  fingers_down_ = 0;
  cancelled_ = false;
  second_tap_ = false;
  dragging_drawer_ = false;
}

desktop::HostRequest apply_gesture(desktop::DesktopController& controller, Gesture gesture,
                                   TouchPoint at) {
  switch (gesture) {
  case Gesture::Tap:
    return controller.handle_pointer_click(at.x, at.y);
  case Gesture::DoubleTap:
    return controller.dispatch(ui::UiAction::LikeOnly);
  case Gesture::SwipeLeft:
    return controller.dispatch(ui::UiAction::NextPreset);
  case Gesture::SwipeRight:
    return controller.dispatch(ui::UiAction::PrevPreset);
  case Gesture::SwipeUp:
    return controller.dispatch(ui::UiAction::OpenScreen, {.screen = ui::UiScreen::Library});
  case Gesture::None:
    break;
  }
  return desktop::HostRequest::None;
}

TouchTarget touch_target(const desktop::DesktopController& controller, TouchPoint at) {
  if (controller.is_point_in_drawer(at.x, at.y)) {
    return TouchTarget::Drawer;
  }
  if (!controller.is_point_on_visual(at.x, at.y)) {
    return TouchTarget::Panel;
  }
  return ui::is_sheet(controller.state().screen) ? TouchTarget::BesideSheet : TouchTarget::Visual;
}

void touch_down(desktop::DesktopController& controller, TouchTracker& tracker, std::uint64_t finger,
                TouchPoint at, std::uint64_t timestamp_ns, float density, bool from_system_edge) {
  controller.handle_pointer_motion(at.x, at.y); // Controls do not hide under a finger.
  tracker.down(finger, at, timestamp_ns, touch_target(controller, at), density, from_system_edge);
  touch_tick(controller, tracker, timestamp_ns);
}

desktop::HostRequest touch_up(desktop::DesktopController& controller, TouchTracker& tracker,
                              std::uint64_t finger, TouchPoint at, std::uint64_t timestamp_ns,
                              float density) {
  const std::optional<Gesture> gesture = tracker.up(finger, at, timestamp_ns, density);
  touch_tick(controller, tracker, timestamp_ns); // An earlier tap comes before this stroke.
  return gesture ? apply_gesture(controller, *gesture, at) : desktop::HostRequest::None;
}

void touch_tick(desktop::DesktopController& controller, TouchTracker& tracker,
                std::uint64_t now_ns) {
  if (tracker.take_single_tap(now_ns)) {
    toggle_controls(controller);
  }
}

} // namespace spectrae::hosts::android
