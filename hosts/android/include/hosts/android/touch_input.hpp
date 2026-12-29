#pragma once

#include "shell/controller.hpp"

#include <array>
#include <cstddef>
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
  Visual,         // The bare visual: a tap waits for a second one.
  BesideSheet,    // The visual next to an open panel: taps act at once.
  Panel,          // A button, a panel, or an opaque screen: taps act at once, no swipes.
  Library,        // The open library grid: vertical drags scroll it, no swipes.
  LibraryChips,   // The library filter chip strip: horizontal drags scroll chips, vertical scroll
                  // grid.
  Settings,       // Settings or Listening to: vertical drags scroll the rows, no swipes.
  SettingsSlider, // The bass reaction slider in Settings: drags adjust it live.
};

// What a stroke that sets out downwards pulls, if it does.
enum class Pull : std::uint8_t {
  None,
  Drawer,
  Controls, // A button that a tap slips on is still pressed: it takes more than the tap slop.
};

struct ScrollDelta {
  float dx = 0.0F; // Positive scrolls right to later chips.
  float dy = 0.0F; // Positive scrolls down to later cards/rows.
  std::optional<float> slider_x{};
  std::optional<float> drawer_y{}; // How far below where it took the drawer the finger is.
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
  // Movement inside an open library past this threshold enters drag-scrolling.
  float library_drag_slop_dp = 10.0F;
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
  // Deterministic momentum parameters, driven strictly by event and frame timestamps.
  double fling_window_seconds = 0.1;
  float fling_min_velocity_dp = 50.0F;
  float fling_max_velocity_dp = 4000.0F;
  float fling_stop_velocity_dp = 10.0F;
  float fling_friction = 4.0F;
  // A drawer let go at least this fast goes the way of the finger. Slower, it closes once this part
  // of it is below the screen.
  float drawer_fling_velocity_dp = 400.0F;
  float drawer_close_part = 1.0F / 3.0F;
  // A finger on the drawer that did not move for longer than this was at rest.
  double drawer_rest_seconds = 0.04;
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
  // With `pull`, a stroke that sets out downwards moves the drawer or the controls instead of
  // what is in them, until the finger lifts.
  void down(std::uint64_t finger, TouchPoint point, std::uint64_t timestamp_ns, TouchTarget target,
            float density, bool from_system_edge = false, Pull pull = Pull::None,
            const GestureThresholds& thresholds = {});
  // Tracks finger movement. Inside the library grid, vertical motion past
  // `library_drag_slop_dp * density` enters grid scrolling; inside the chip strip, horizontal
  // motion scrolls chips (and vertical falls back to scrolling the grid). Returns scroll deltas in
  // viewport pixels.
  ScrollDelta motion(std::uint64_t finger, TouchPoint point, std::uint64_t timestamp_ns,
                     float density, const GestureThresholds& thresholds = {});
  // Returns the gesture when `finger` ends the tracked stroke, otherwise nullopt. A stroke that
  // transitioned into library scrolling always returns Gesture::None so scrolling never triggers a
  // tap-to-select, and starts deterministic momentum from recent event timestamps.
  std::optional<Gesture> up(std::uint64_t finger, TouchPoint point, std::uint64_t timestamp_ns,
                            float density, const GestureThresholds& thresholds = {});
  // True once, when a held tap turns out to be a single tap: its window has passed, or a later
  // stroke ruled out the double tap. Ask after down() and up(), before acting on what up()
  // returned, and on every frame.
  [[nodiscard]] bool take_single_tap(std::uint64_t now_ns,
                                     const GestureThresholds& thresholds = {});
  // Advances deterministic scroll momentum from frame timestamps (never wall clock).
  ScrollDelta take_momentum_scroll(std::uint64_t now_ns, float density,
                                   const GestureThresholds& thresholds = {});
  void stop_momentum_x();
  void stop_momentum_y();
  void cancel();

  [[nodiscard]] bool is_dragging_library() const {
    return drag_mode_ == DragMode::Library || drag_mode_ == DragMode::Settings;
  }
  [[nodiscard]] bool is_dragging_chips() const {
    return drag_mode_ == DragMode::Chips;
  }
  [[nodiscard]] bool is_dragging_slider() const {
    return drag_mode_ == DragMode::Slider;
  }
  [[nodiscard]] bool is_pulling_drawer() const {
    return drag_mode_ == DragMode::Drawer;
  }
  // Pixels per second, positive down, of the last stroke that pulled the drawer as it ended.
  [[nodiscard]] float drawer_velocity() const {
    return drawer_velocity_;
  }
  [[nodiscard]] bool has_momentum() const {
    return momentum_vx_ != 0.0F || momentum_vy_ != 0.0F;
  }

private:
  enum class DragMode : std::uint8_t {
    None,
    Library,
    Chips,
    Settings,
    Slider,
    Drawer,
  };
  struct HeldTap {
    TouchPoint at;
    std::uint64_t up_ns = 0;
    bool due = false; // Ruled out as the first half of a double tap.
  };
  struct VelocitySample {
    std::uint64_t from_ns = 0;
    std::uint64_t to_ns = 0;
    float delta_px = 0.0F;
  };
  static constexpr std::size_t kMaxVelocitySamples = 8;

  void release_held_tap();
  void reset_samples();
  void record_sample(std::uint64_t to_ns, float delta_px);
  void record_drawer_sample(std::uint64_t to_ns, float delta_px,
                            const GestureThresholds& thresholds);
  [[nodiscard]] float compute_velocity(std::uint64_t up_ns, float density,
                                       const GestureThresholds& thresholds) const;

  std::optional<std::uint64_t> finger_;
  std::optional<HeldTap> held_;
  TouchPoint start_{};
  TouchPoint last_{};
  std::uint64_t start_ns_ = 0;
  std::uint64_t last_ns_ = 0; // When the finger was at `last_`, until the drag begins.
  std::uint64_t last_sample_ns_ = 0;
  TouchTarget target_ = TouchTarget::Visual;
  bool cancelled_ = false;
  bool from_system_edge_ = false;
  Pull pull_ = Pull::None;
  float drawer_anchor_y_ = 0.0F; // Where the finger was when it took the drawer.
  float drawer_velocity_ = 0.0F;
  bool second_tap_ = false; // This stroke may complete a double tap.
  DragMode drag_mode_ = DragMode::None;
  int fingers_down_ = 0;

  std::array<VelocitySample, kMaxVelocitySamples> samples_{};
  std::size_t sample_count_ = 0;
  std::size_t sample_write_ = 0;

  float momentum_vx_ = 0.0F;
  float momentum_vy_ = 0.0F;
  std::optional<std::uint64_t> last_momentum_ns_;
};

// Applies a gesture to the overlay controller: a tap goes through the pointer hit test (show,
// button, hide, or close), a double tap likes, and swipes change the preset or open the library.
// Neither double taps nor swipes reveal hidden controls.
shell::HostRequest apply_gesture(shell::Controller& controller, Gesture gesture, TouchPoint at);

[[nodiscard]] TouchTarget touch_target(const shell::Controller& controller, TouchPoint at);

// The host passes its finger events and frame times through these: they hit test, track, and apply.
void touch_down(shell::Controller& controller, TouchTracker& tracker, std::uint64_t finger,
                TouchPoint at, std::uint64_t timestamp_ns, float density, bool from_system_edge);
void touch_motion(shell::Controller& controller, TouchTracker& tracker, std::uint64_t finger,
                  TouchPoint at, std::uint64_t timestamp_ns, float density);
shell::HostRequest touch_up(shell::Controller& controller, TouchTracker& tracker,
                            std::uint64_t finger, TouchPoint at, std::uint64_t timestamp_ns,
                            float density);
// Android took the touch away, or the app leaves the screen: whatever was dragged goes back.
void touch_cancel(shell::Controller& controller, TouchTracker& tracker);
void touch_tick(shell::Controller& controller, TouchTracker& tracker, std::uint64_t now_ns,
                float density = 1.0F);

} // namespace spectrae::hosts::android
