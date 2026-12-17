#pragma once

#include "hosts/desktop/desktop_controller.hpp"

#include <cstdint>
#include <optional>

namespace spectrae::hosts::android {

// What a finished one-finger stroke means.
enum class Gesture : std::uint8_t {
  None, // Nothing to do now: too long, cancelled, or a tap that waits for a second one.
  Tap,
  DoubleTap,  // Like; never removes a like.
  SwipeLeft,  // The finger moved left: next preset.
  SwipeRight, // The finger moved right: previous preset.
  SwipeUp,    // Open the library.
};

// What lies under a finger when it touches down.
enum class TouchTarget : std::uint8_t {
  Visual,      // The bare visual: a tap waits for a second one.
  BesideSheet, // The visual next to an open panel: taps act at once.
  Panel,       // A button, a panel, or an opaque screen: taps act at once, no swipes.
  Drawer,      // The open library: drags scroll it, no swipes.
};

struct TouchPoint {
  float x = 0.0F; // Viewport pixels.
  float y = 0.0F;
};

// How far from each viewport edge Android keeps gestures for itself, in pixels.
struct EdgeInsets {
  float left = 0.0F;
  float top = 0.0F;
  float right = 0.0F;
  float bottom = 0.0F;
};

// The insets the overlay is laid out in. `safe_area` is SDL's, which on Android 11+ also covers the
// Back gesture areas at the sides. Those are for swipes, not for keeping buttons out, so left and
// right come from `bars_and_cutout`, the system bars and display cutout, when the host has them.
[[nodiscard]] ui::Insets layout_insets(ui::Insets safe_area,
                                       const std::optional<EdgeInsets>& bars_and_cutout);

// Stroke thresholds in dp, scaled by the viewport density.
struct GestureThresholds {
  float tap_slop_dp = 24.0F;
  // Vertical movement inside an open preset drawer past this threshold enters drag-scrolling.
  float drawer_drag_slop_dp = 10.0F;
  float swipe_min_dp = 64.0F;
  // The movement along a swipe must exceed the movement across it by this factor.
  float swipe_axis_ratio = 1.5F;
  float double_tap_slop_dp = 48.0F;
  // Swipes this close to an edge are Android's, even when it reports a smaller inset or none.
  float system_edge_min_dp = 24.0F;
  double tap_max_seconds = 0.8;
  double swipe_max_seconds = 1.0;
  // From the first tap's release to the second tap's touch.
  double double_tap_seconds = 0.26;
};

// Classifies one stroke on its own: never DoubleTap.
[[nodiscard]] Gesture classify_stroke(TouchPoint down, TouchPoint up, double duration_seconds,
                                      float density, const GestureThresholds& thresholds = {});

[[nodiscard]] bool in_system_gesture_area(TouchPoint at, std::uint32_t width, std::uint32_t height,
                                          const EdgeInsets& insets, float density,
                                          const GestureThresholds& thresholds = {});

// Follows the first finger of a touch sequence. Extra fingers cancel the stroke, so a pinch or a
// two-finger drag never triggers anything. Holds a tap on the bare visual until it can no longer
// become a double tap. Timestamps are SDL event and frame times in nanoseconds.
class TouchTracker {
public:
  // A stroke from a system edge is never a swipe: Android's Home and Back gestures start there.
  void down(std::uint64_t finger, TouchPoint point, std::uint64_t timestamp_ns, TouchTarget target,
            float density, bool from_system_edge = false, const GestureThresholds& thresholds = {});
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
  // True once, when a held tap turns out to be a single tap: its window has passed, or a later
  // stroke ruled out the double tap. Ask after down() and up(), before acting on what up()
  // returned, and on every frame.
  [[nodiscard]] bool take_single_tap(std::uint64_t now_ns,
                                     const GestureThresholds& thresholds = {});
  void cancel();

  [[nodiscard]] bool is_dragging_drawer() const {
    return dragging_drawer_;
  }

private:
  struct HeldTap {
    TouchPoint at;
    std::uint64_t up_ns = 0;
    bool due = false; // Ruled out as the first half of a double tap.
  };
  void release_held_tap();

  std::optional<std::uint64_t> finger_;
  std::optional<HeldTap> held_;
  TouchPoint start_{};
  TouchPoint last_{};
  std::uint64_t start_ns_ = 0;
  TouchTarget target_ = TouchTarget::Visual;
  bool cancelled_ = false;
  bool from_system_edge_ = false;
  bool second_tap_ = false; // This stroke may complete a double tap.
  bool dragging_drawer_ = false;
  int fingers_down_ = 0;
};

// Applies a gesture to the overlay controller: a tap goes through the pointer hit test (show,
// button, hide, or close), a double tap likes, and swipes change the preset or open the library.
// Neither double taps nor swipes reveal hidden controls.
desktop::HostRequest apply_gesture(desktop::DesktopController& controller, Gesture gesture,
                                   TouchPoint at);

[[nodiscard]] TouchTarget touch_target(const desktop::DesktopController& controller, TouchPoint at);

// The host passes its finger events and frame times through these: they hit test, track, and apply.
void touch_down(desktop::DesktopController& controller, TouchTracker& tracker, std::uint64_t finger,
                TouchPoint at, std::uint64_t timestamp_ns, float density, bool from_system_edge);
desktop::HostRequest touch_up(desktop::DesktopController& controller, TouchTracker& tracker,
                              std::uint64_t finger, TouchPoint at, std::uint64_t timestamp_ns,
                              float density);
void touch_tick(desktop::DesktopController& controller, TouchTracker& tracker,
                std::uint64_t now_ns);

} // namespace spectrae::hosts::android
