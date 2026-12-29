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
void toggle_controls(shell::Controller& controller) {
  if (!ui::is_sheet(controller.state().screen)) {
    controller.dispatch(ui::UiAction::ToggleOverlay);
  }
}

bool scroll_list(shell::Controller& controller, float dy) {
  return controller.state().screen == ui::UiScreen::Library ? controller.scroll_library(dy)
                                                            : controller.scroll_settings(dy);
}

// Whether the drawer, let go where it is now, closes.
bool closes_drawer(const shell::Controller& controller, float velocity, float density,
                   const GestureThresholds& thresholds = {}) {
  if (std::abs(velocity) >= thresholds.drawer_fling_velocity_dp * density_or_one(density)) {
    return velocity > 0.0F;
  }
  const float reveal = controller.state().reveals[ui::panel_surface(controller.state().screen)];
  return 1.0F - reveal >= thresholds.drawer_close_part;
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
                        TouchTarget target, float density, bool from_system_edge, Pull pull,
                        const GestureThresholds& thresholds) {
  ++fingers_down_;
  if (fingers_down_ != 1) {
    cancelled_ = true;
    drag_mode_ = DragMode::None;
    reset_samples();
    release_held_tap();
    return;
  }
  finger_ = finger;
  start_ = point;
  last_ = point;
  start_ns_ = timestamp_ns;
  last_ns_ = timestamp_ns;
  last_sample_ns_ = timestamp_ns;
  target_ = target;
  pull_ = pull;
  cancelled_ = false;
  from_system_edge_ = from_system_edge;
  second_tap_ = false;
  drag_mode_ = DragMode::None;
  reset_samples();
  momentum_vx_ = 0.0F;
  momentum_vy_ = 0.0F;
  last_momentum_ns_.reset();
  if (!held_) {
    return;
  }
  if (target == TouchTarget::Panel || target == TouchTarget::Library ||
      target == TouchTarget::LibraryChips || target == TouchTarget::Settings ||
      target == TouchTarget::SettingsSlider) {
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

void TouchTracker::reset_samples() {
  sample_count_ = 0;
  sample_write_ = 0;
}

void TouchTracker::record_sample(std::uint64_t to_ns, float delta_px) {
  samples_[sample_write_] = VelocitySample{
      .from_ns = last_sample_ns_,
      .to_ns = to_ns,
      .delta_px = delta_px,
  };
  sample_write_ = (sample_write_ + 1U) % kMaxVelocitySamples;
  sample_count_ = std::min(sample_count_ + 1U, kMaxVelocitySamples);
  if (to_ns >= last_sample_ns_) {
    last_sample_ns_ = to_ns;
  }
}

// The first movement after a rest says nothing of its speed, and must not slow a fling down.
void TouchTracker::record_drawer_sample(std::uint64_t to_ns, float delta_px,
                                        const GestureThresholds& thresholds) {
  if (seconds_between(last_sample_ns_, to_ns) > thresholds.drawer_rest_seconds) {
    last_sample_ns_ = to_ns;
    return;
  }
  record_sample(to_ns, delta_px);
}

float TouchTracker::compute_velocity(std::uint64_t up_ns, float density,
                                     const GestureThresholds& thresholds) const {
  if (sample_count_ == 0U) {
    return 0.0F;
  }
  float total_delta = 0.0F;
  std::uint64_t earliest_from = up_ns;
  bool any = false;
  for (std::size_t i = 0; i < sample_count_; ++i) {
    const VelocitySample& s = samples_[i];
    if (s.to_ns > up_ns || seconds_between(s.to_ns, up_ns) > thresholds.fling_window_seconds) {
      continue;
    }
    total_delta += s.delta_px;
    earliest_from = any ? std::min(earliest_from, s.from_ns) : s.from_ns;
    any = true;
  }
  if (!any) {
    return 0.0F;
  }
  const double dt = std::max(seconds_between(earliest_from, up_ns), 0.004);
  const float scale = density_or_one(density);
  const float velocity = static_cast<float>(total_delta / dt);
  if (std::abs(velocity) < thresholds.fling_min_velocity_dp * scale) {
    return 0.0F;
  }
  const float limit = thresholds.fling_max_velocity_dp * scale;
  return std::clamp(velocity, -limit, limit);
}

ScrollDelta TouchTracker::motion(std::uint64_t finger, TouchPoint point, std::uint64_t timestamp_ns,
                                 float density, const GestureThresholds& thresholds) {
  if (cancelled_ || finger_ != finger ||
      (pull_ == Pull::None && target_ != TouchTarget::Library &&
       target_ != TouchTarget::LibraryChips && target_ != TouchTarget::Settings &&
       target_ != TouchTarget::SettingsSlider)) {
    return {};
  }
  if (!std::isfinite(point.x) || !std::isfinite(point.y)) {
    return {};
  }
  const float scale = density_or_one(density);
  if (pull_ != Pull::None && drag_mode_ == DragMode::None) {
    const float total_dy = point.y - start_.y;
    const float slop_px =
        (pull_ == Pull::Controls ? thresholds.tap_slop_dp : thresholds.library_drag_slop_dp) *
        scale;
    if (total_dy >= slop_px && total_dy >= std::abs(point.x - start_.x)) {
      drag_mode_ = DragMode::Drawer;
      // Not from where the finger came down, or the drawer would jump by the way so far.
      drawer_anchor_y_ = std::max(start_.y + slop_px, last_.y);
      last_sample_ns_ = last_ns_;
      record_drawer_sample(timestamp_ns, point.y - last_.y, thresholds);
      last_ = point;
      return {.drawer_y = point.y - drawer_anchor_y_};
    }
    last_ = point;
    last_ns_ = timestamp_ns;
    if (target_ == TouchTarget::Panel) {
      return {}; // Nothing there scrolls.
    }
  }
  if (target_ == TouchTarget::SettingsSlider && drag_mode_ != DragMode::Drawer) {
    if (drag_mode_ == DragMode::None) {
      const float total_dx = point.x - start_.x;
      const float total_dy = point.y - start_.y;
      const float slop_px = thresholds.library_drag_slop_dp * scale;
      if (std::abs(total_dy) >= slop_px && std::abs(total_dy) > std::abs(total_dx) * 1.5F) {
        drag_mode_ = DragMode::Settings;
        last_ = point;
        record_sample(timestamp_ns, -total_dy);
        return {.dx = 0.0F, .dy = -total_dy};
      }
      if (std::abs(total_dx) < slop_px * 0.5F ||
          (pull_ != Pull::None && total_dy > std::abs(total_dx))) {
        return {};
      }
      drag_mode_ = DragMode::Slider;
    }
    if (drag_mode_ == DragMode::Slider) {
      last_ = point;
      return {.slider_x = point.x};
    }
  }
  if (drag_mode_ == DragMode::None) {
    const float total_dx = point.x - start_.x;
    const float total_dy = point.y - start_.y;
    const float slop_px = thresholds.library_drag_slop_dp * scale;
    if (target_ == TouchTarget::LibraryChips) {
      if (std::abs(total_dx) >= slop_px && std::abs(total_dx) > std::abs(total_dy)) {
        drag_mode_ = DragMode::Chips;
        last_ = point;
        record_sample(timestamp_ns, -total_dx);
        return {.dx = -total_dx, .dy = 0.0F};
      }
      if (std::abs(total_dy) >= slop_px && std::abs(total_dy) >= std::abs(total_dx)) {
        drag_mode_ = DragMode::Library;
        last_ = point;
        record_sample(timestamp_ns, -total_dy);
        return {.dx = 0.0F, .dy = -total_dy};
      }
      return {};
    }
    if (std::abs(total_dy) < slop_px || std::abs(total_dy) < std::abs(total_dx)) {
      return {};
    }
    drag_mode_ = target_ == TouchTarget::Settings ? DragMode::Settings : DragMode::Library;
    last_ = point;
    record_sample(timestamp_ns, -total_dy);
    return {.dx = 0.0F, .dy = -total_dy};
  }
  const float dx = point.x - last_.x;
  const float dy = point.y - last_.y;
  last_ = point;
  if (drag_mode_ == DragMode::Drawer) {
    if (dy != 0.0F) {
      record_drawer_sample(timestamp_ns, dy, thresholds);
    }
    return {.drawer_y = point.y - drawer_anchor_y_};
  }
  if (drag_mode_ == DragMode::Chips) {
    if (dx != 0.0F) {
      record_sample(timestamp_ns, -dx);
    }
    return {.dx = -dx, .dy = 0.0F};
  }
  if (dy != 0.0F) {
    record_sample(timestamp_ns, -dy);
  }
  return {.dx = 0.0F, .dy = -dy};
}

std::optional<Gesture> TouchTracker::up(std::uint64_t finger, TouchPoint point,
                                        std::uint64_t timestamp_ns, float density,
                                        const GestureThresholds& thresholds) {
  fingers_down_ = std::max(0, fingers_down_ - 1);
  if (finger_ != finger) {
    return std::nullopt;
  }
  const DragMode finished_drag = drag_mode_;
  const bool scrolled_or_cancelled = cancelled_ || finished_drag != DragMode::None;
  finger_.reset();
  drag_mode_ = DragMode::None;
  if (finished_drag == DragMode::Drawer) {
    drawer_velocity_ = compute_velocity(timestamp_ns, density, thresholds);
  } else if (!cancelled_ && finished_drag != DragMode::None && finished_drag != DragMode::Slider) {
    const float v = compute_velocity(timestamp_ns, density, thresholds);
    if (v != 0.0F) {
      if (finished_drag == DragMode::Chips) {
        momentum_vx_ = v;
        momentum_vy_ = 0.0F;
      } else {
        momentum_vx_ = 0.0F;
        momentum_vy_ = v;
      }
      last_momentum_ns_ = timestamp_ns;
    }
  }
  reset_samples();
  const Gesture gesture =
      scrolled_or_cancelled
          ? Gesture::None
          : classify_stroke(start_, point, seconds_between(start_ns_, timestamp_ns), density,
                            thresholds);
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
  if (swipe && (from_system_edge_ || target_ == TouchTarget::Panel ||
                target_ == TouchTarget::Library || target_ == TouchTarget::LibraryChips ||
                target_ == TouchTarget::Settings || target_ == TouchTarget::SettingsSlider)) {
    return Gesture::None;
  }
  return gesture;
}

ScrollDelta TouchTracker::take_momentum_scroll(std::uint64_t now_ns, float density,
                                               const GestureThresholds& thresholds) {
  if (momentum_vx_ == 0.0F && momentum_vy_ == 0.0F) {
    return {};
  }
  const double dt = last_momentum_ns_.has_value()
                        ? std::clamp(seconds_between(*last_momentum_ns_, now_ns), 0.0, 0.1)
                        : 0.0;
  last_momentum_ns_ = now_ns;
  if (dt <= 0.0 || !(thresholds.fling_friction > 0.0F)) {
    return {};
  }
  const float scale = density_or_one(density);
  const float decay = std::exp(-thresholds.fling_friction * static_cast<float>(dt));
  const float factor = (1.0F - decay) / thresholds.fling_friction;
  const float stop_v = thresholds.fling_stop_velocity_dp * scale;

  const auto step_axis = [decay, factor, stop_v](float& v) {
    if (v == 0.0F) {
      return 0.0F;
    }
    const float d = v * factor;
    v *= decay;
    if (std::abs(v) < stop_v) {
      v = 0.0F;
    }
    return d;
  };
  const float dx = step_axis(momentum_vx_);
  const float dy = step_axis(momentum_vy_);
  if (momentum_vx_ == 0.0F && momentum_vy_ == 0.0F) {
    last_momentum_ns_.reset();
  }
  return {.dx = dx, .dy = dy};
}

void TouchTracker::stop_momentum_x() {
  momentum_vx_ = 0.0F;
  if (momentum_vy_ == 0.0F) {
    last_momentum_ns_.reset();
  }
}

void TouchTracker::stop_momentum_y() {
  momentum_vy_ = 0.0F;
  if (momentum_vx_ == 0.0F) {
    last_momentum_ns_.reset();
  }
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
  drag_mode_ = DragMode::None;
  reset_samples();
  momentum_vx_ = 0.0F;
  momentum_vy_ = 0.0F;
  last_momentum_ns_.reset();
}

shell::HostRequest apply_gesture(shell::Controller& controller, Gesture gesture, TouchPoint at) {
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
  return shell::HostRequest::None;
}

TouchTarget touch_target(const shell::Controller& controller, TouchPoint at) {
  if (controller.is_point_in_library_chips(at.x, at.y)) {
    return TouchTarget::LibraryChips;
  }
  if (controller.is_point_in_library(at.x, at.y)) {
    return TouchTarget::Library;
  }
  if (controller.is_point_in_settings_slider(at.x, at.y)) {
    return TouchTarget::SettingsSlider;
  }
  if (controller.is_point_in_settings(at.x, at.y)) {
    return TouchTarget::Settings;
  }
  if (!controller.is_point_on_visual(at.x, at.y)) {
    return TouchTarget::Panel;
  }
  return ui::is_sheet(controller.state().screen) ? TouchTarget::BesideSheet : TouchTarget::Visual;
}

void touch_down(shell::Controller& controller, TouchTracker& tracker, std::uint64_t finger,
                TouchPoint at, std::uint64_t timestamp_ns, float density, bool from_system_edge) {
  controller.handle_pointer_motion(at.x, at.y); // Controls do not hide under a finger.
  const Pull pull = from_system_edge || !controller.can_pull_drawer(at.x, at.y) ? Pull::None
                    : controller.state().screen == ui::UiScreen::Controls       ? Pull::Controls
                                                                                : Pull::Drawer;
  tracker.down(finger, at, timestamp_ns, touch_target(controller, at), density, from_system_edge,
               pull);
  if (!tracker.is_pulling_drawer()) {
    controller.release_drawer(false); // A second finger ended the pull.
  }
  touch_tick(controller, tracker, timestamp_ns, density);
}

void touch_motion(shell::Controller& controller, TouchTracker& tracker, std::uint64_t finger,
                  TouchPoint at, std::uint64_t timestamp_ns, float density) {
  const bool was_pulling = tracker.is_pulling_drawer();
  const ScrollDelta delta = tracker.motion(finger, at, timestamp_ns, density);
  if (delta.drawer_y) {
    if (!was_pulling) {
      controller.grab_drawer();
    }
    controller.pull_drawer(*delta.drawer_y);
  }
  if (delta.slider_x) {
    controller.set_bass_slider_at(*delta.slider_x);
  }
  if (delta.dx != 0.0F) {
    controller.scroll_library_chips(delta.dx);
  }
  if (delta.dy != 0.0F) {
    scroll_list(controller, delta.dy);
  }
}

shell::HostRequest touch_up(shell::Controller& controller, TouchTracker& tracker,
                            std::uint64_t finger, TouchPoint at, std::uint64_t timestamp_ns,
                            float density) {
  const bool was_pulling = tracker.is_pulling_drawer();
  const std::optional<Gesture> gesture = tracker.up(finger, at, timestamp_ns, density);
  if (was_pulling && !tracker.is_pulling_drawer()) {
    controller.release_drawer(closes_drawer(controller, tracker.drawer_velocity(), density));
  }
  touch_tick(controller, tracker, timestamp_ns,
             density); // An earlier tap comes before this stroke.
  return gesture ? apply_gesture(controller, *gesture, at) : shell::HostRequest::None;
}

void touch_cancel(shell::Controller& controller, TouchTracker& tracker) {
  tracker.cancel();
  controller.release_drawer(false);
}

void touch_tick(shell::Controller& controller, TouchTracker& tracker, std::uint64_t now_ns,
                float density) {
  if (tracker.take_single_tap(now_ns)) {
    toggle_controls(controller);
  }
  const ScrollDelta momentum = tracker.take_momentum_scroll(now_ns, density);
  if (momentum.dx != 0.0F && !controller.scroll_library_chips(momentum.dx)) {
    tracker.stop_momentum_x();
  }
  if (momentum.dy != 0.0F && !scroll_list(controller, momentum.dy)) {
    tracker.stop_momentum_y();
  }
}

} // namespace spectrae::hosts::android
