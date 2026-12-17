#pragma once

#include "hosts/desktop/desktop_controller.hpp"

#include <cstdint>
#include <optional>

namespace spectrae::hosts::android {

// What a finished one-finger stroke means.
enum class Gesture : std::uint8_t {
  None, // Too long, too vertical, or cancelled by a second finger.
  Tap,
  SwipeLeft,  // The finger moved left: next preset.
  SwipeRight, // The finger moved right: previous preset.
};

struct TouchPoint {
  float x = 0.0F; // Viewport pixels.
  float y = 0.0F;
};

// Stroke thresholds in dp, scaled by the viewport density.
struct GestureThresholds {
  float tap_slop_dp = 24.0F;
  // Vertical movement inside an open preset drawer past this threshold enters drag-scrolling.
  float drawer_drag_slop_dp = 10.0F;
  float swipe_min_dp = 64.0F;
  // |dx| must exceed |dy| by this factor for a swipe.
  float swipe_axis_ratio = 1.5F;
  double tap_max_seconds = 0.8;
  double swipe_max_seconds = 1.0;
};

[[nodiscard]] Gesture classify_stroke(TouchPoint down, TouchPoint up, double duration_seconds,
                                      float density, const GestureThresholds& thresholds = {});

// Follows the first finger of a touch sequence. Extra fingers cancel the stroke, so a pinch or a
// two-finger drag never triggers anything. Timestamps are SDL event times in nanoseconds.
class TouchTracker {
public:
  void down(std::uint64_t finger, TouchPoint point, std::uint64_t timestamp_ns,
            bool started_in_drawer = false);
  // Tracks finger movement. When the stroke began inside an open preset drawer and moves
  // vertically past `drawer_drag_slop_dp * density`, transitions into drawer-scrolling mode and
  // returns the vertical scroll delta in viewport pixels (positive scrolls down the list).
  // Otherwise returns 0.0F.
  float motion(std::uint64_t finger, TouchPoint point, float density,
               const GestureThresholds& thresholds = {});
  // Returns the gesture when `finger` ends the tracked stroke, otherwise nullopt. A stroke that
  // transitioned into drawer-scrolling always returns Gesture::None so scrolling never triggers a
  // tap-to-select.
  std::optional<Gesture> up(std::uint64_t finger, TouchPoint point, std::uint64_t timestamp_ns,
                            float density);
  void cancel();

  [[nodiscard]] bool is_dragging_drawer() const {
    return dragging_drawer_;
  }

private:
  std::optional<std::uint64_t> finger_;
  TouchPoint start_{};
  TouchPoint last_{};
  std::uint64_t start_ns_ = 0;
  bool cancelled_ = false;
  bool started_in_drawer_ = false;
  bool dragging_drawer_ = false;
  int fingers_down_ = 0;
};

// Applies a gesture to the overlay controller: a tap goes through the pointer hit test (show,
// button, hide, or close), and swipes change the preset without revealing a hidden overlay.
desktop::HostRequest apply_gesture(desktop::DesktopController& controller, Gesture gesture,
                                   TouchPoint at);

} // namespace spectrae::hosts::android
