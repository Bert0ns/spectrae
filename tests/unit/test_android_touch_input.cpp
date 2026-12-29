#include "app/session.hpp"
#include "hosts/android/touch_input.hpp"
#include "ports/i_clock.hpp"
#include "shell/controller.hpp"
#include "shell/host_support.hpp"
#include "ui/layout.hpp"
#include "ui/long_text.hpp"

#include "contract/null_visualizer_engine.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace spectrae;
using hosts::android::apply_gesture;
using hosts::android::classify_stroke;
using hosts::android::EdgeInsets;
using hosts::android::Gesture;
using hosts::android::in_system_gesture_area;
using hosts::android::layout_insets;
using hosts::android::ScrollDelta;
using hosts::android::touch_cancel;
using hosts::android::touch_down;
using hosts::android::touch_motion;
using hosts::android::touch_target;
using hosts::android::touch_tick;
using hosts::android::touch_up;
using hosts::android::TouchPoint;
using hosts::android::TouchTarget;
using hosts::android::TouchTracker;
using shell::Controller;

namespace {

constexpr float kDensity = 3.0F; // 48 dp = 144 px.
constexpr std::uint64_t kMs = 1'000'000;

std::vector<core::PresetMetadata> test_presets() {
  return {
      {.id = "a", .name = "ALPHA", .path = "a", .tier = core::PresetTier::TvSafe},
      {.id = "b", .name = "BRAVO", .path = "b", .tier = core::PresetTier::TvSafe},
      {.id = "c", .name = "CHARLIE", .path = "c", .tier = core::PresetTier::TvSafe},
  };
}

struct Rig {
  ports::FixedClock clock;
  contract::NullVisualizerEngine engine;
  shell::BuiltinPresetRepository repository;
  app::Session session{clock, nullptr, &engine, &repository};
  Controller controller;

  explicit Rig(std::vector<core::PresetMetadata> presets = test_presets())
      : repository(std::move(presets)) {
    session.start();
    session.tick({0, 1080, 2400});
    controller.set_viewport(ui::mobile_viewport());
    controller.set_input_mode(ui::InputMode::Touch);
    controller.bind_session(&session);
  }

  [[nodiscard]] std::string current_id() const {
    const core::PresetMetadata* preset = session.director().current_preset();
    return preset == nullptr ? std::string() : preset->id;
  }
};

TouchPoint widget_center(const Controller& controller, std::string_view id) {
  const ui::LayoutResult layout =
      ui::compute_layout(controller.state(), controller.viewport(), ui::InputMode::Touch);
  for (const ui::WidgetBox& widget : layout.widgets) {
    if (widget.id == id && widget.visible) {
      return {widget.rect.x + widget.rect.w / 2.0F, widget.rect.y + widget.rect.h / 2.0F};
    }
  }
  FAIL("widget not found: " << id);
  return {};
}

// Feeds whole strokes through the same calls the Android host makes. Times are in milliseconds.
struct Fingers {
  Rig rig;
  TouchTracker tracker;
  std::uint64_t now_ms = 1000;

  void down(TouchPoint at, bool from_system_edge = false, std::uint64_t finger = 1) {
    touch_down(rig.controller, tracker, finger, at, now_ms * kMs, kDensity, from_system_edge);
  }
  shell::HostRequest up(TouchPoint at, std::uint64_t finger = 1) {
    return touch_up(rig.controller, tracker, finger, at, now_ms * kMs, kDensity);
  }
  void move(TouchPoint at, std::uint64_t finger = 1) {
    touch_motion(rig.controller, tracker, finger, at, now_ms * kMs, kDensity);
  }
  void stroke(TouchPoint from, TouchPoint to, bool from_system_edge = false) {
    down(from, from_system_edge);
    now_ms += 100;
    up(to);
  }
  void tap(TouchPoint at) {
    down(at);
    now_ms += 50;
    up(at);
  }
  // Frames go by, as in the host's render loop.
  void wait(std::uint64_t ms) {
    now_ms += ms;
    touch_tick(rig.controller, tracker, now_ms * kMs);
  }
  [[nodiscard]] ui::UiScreen screen() const {
    return rig.controller.state().screen;
  }
  [[nodiscard]] bool liked() const {
    return rig.session.director().current_preset()->favorite;
  }
};

constexpr TouchPoint kVisual{540.0F, 1200.0F};

TEST_CASE("the layout keeps only bars and cutouts clear at the sides", "[android][insets]") {
  // SDL's safe area on Android 11+ includes the 90 px Back gesture areas at both sides.
  const spectrae::ui::Insets safe_area{90.0F, 120.0F, 90.0F, 96.0F};
  CHECK(layout_insets(safe_area, EdgeInsets{}) == spectrae::ui::Insets{0.0F, 120.0F, 0.0F, 96.0F});
  // A cutout or a navigation bar at a side still counts.
  CHECK(layout_insets(safe_area, EdgeInsets{.left = 105.0F, .top = 1.0F, .bottom = 2.0F}) ==
        spectrae::ui::Insets{105.0F, 120.0F, 0.0F, 96.0F});
  // Below Android 11, or before the window has insets, SDL's values stand.
  CHECK(layout_insets(safe_area, std::nullopt) == safe_area);
}

} // namespace

TEST_CASE("short strokes are taps and long horizontal strokes are swipes", "[android]") {
  const TouchPoint origin{500.0F, 1000.0F};
  CHECK(classify_stroke(origin, origin, 0.1, kDensity) == Gesture::Tap);
  CHECK(classify_stroke(origin, {560.0F, 1030.0F}, 0.2, kDensity) == Gesture::Tap);
  CHECK(classify_stroke(origin, origin, 2.0, kDensity) == Gesture::None); // Long press.

  CHECK(classify_stroke(origin, {200.0F, 1040.0F}, 0.3, kDensity) == Gesture::SwipeLeft);
  CHECK(classify_stroke(origin, {800.0F, 960.0F}, 0.3, kDensity) == Gesture::SwipeRight);
  // Too short, too vertical, or too slow.
  CHECK(classify_stroke(origin, {350.0F, 1000.0F}, 0.3, kDensity) == Gesture::None);
  CHECK(classify_stroke(origin, {200.0F, 1400.0F}, 0.3, kDensity) == Gesture::None);
  CHECK(classify_stroke(origin, {200.0F, 1000.0F}, 1.5, kDensity) == Gesture::None);

  CHECK(classify_stroke(origin, {540.0F, 700.0F}, 0.3, kDensity) == Gesture::SwipeUp);
  // Swipe up near misses: under 64 dp (192 px), |dy| under 1.5 |dx|, over 1 s. Down is nothing.
  CHECK(classify_stroke(origin, {500.0F, 808.0F}, 0.3, kDensity) == Gesture::SwipeUp);
  CHECK(classify_stroke(origin, {500.0F, 809.0F}, 0.3, kDensity) == Gesture::None);
  CHECK(classify_stroke(origin, {700.0F, 700.0F}, 0.3, kDensity) == Gesture::SwipeUp);
  CHECK(classify_stroke(origin, {701.0F, 700.0F}, 0.3, kDensity) == Gesture::None);
  CHECK(classify_stroke(origin, {500.0F, 700.0F}, 1.0, kDensity) == Gesture::SwipeUp);
  CHECK(classify_stroke(origin, {500.0F, 700.0F}, 1.01, kDensity) == Gesture::None);
  CHECK(classify_stroke(origin, {500.0F, 1400.0F}, 0.3, kDensity) == Gesture::None);

  // Thresholds scale with density: 200 px is a swipe at 1x but not at 4x.
  CHECK(classify_stroke(origin, {300.0F, 1000.0F}, 0.3, 1.0F) == Gesture::SwipeLeft);
  CHECK(classify_stroke(origin, {300.0F, 1000.0F}, 0.3, 4.0F) == Gesture::None);

  const float nan = std::numeric_limits<float>::quiet_NaN();
  CHECK(classify_stroke(origin, {nan, 0.0F}, 0.1, kDensity) == Gesture::None);
  CHECK(classify_stroke(origin, origin, -1.0, kDensity) == Gesture::None);
  CHECK(classify_stroke(origin, origin, 0.1, 0.0F) == Gesture::Tap);
}

TEST_CASE("the touch tracker follows one finger and a second finger cancels", "[android]") {
  TouchTracker tracker;
  tracker.down(7, {100.0F, 100.0F}, 0, TouchTarget::BesideSheet, kDensity);
  CHECK(tracker.up(7, {100.0F, 100.0F}, 100 * kMs, kDensity) == Gesture::Tap);

  tracker.down(7, {900.0F, 100.0F}, 0, TouchTarget::BesideSheet, kDensity);
  CHECK(tracker.up(7, {300.0F, 120.0F}, 250 * kMs, kDensity) == Gesture::SwipeLeft);

  // A pinch: the second finger cancels the first finger's stroke.
  tracker.down(1, {100.0F, 100.0F}, 0, TouchTarget::BesideSheet, kDensity);
  tracker.down(2, {200.0F, 200.0F}, 10 * kMs, TouchTarget::BesideSheet, kDensity);
  CHECK_FALSE(tracker.up(2, {200.0F, 200.0F}, 50 * kMs, kDensity).has_value());
  CHECK(tracker.up(1, {100.0F, 100.0F}, 60 * kMs, kDensity) == Gesture::None);

  // An up for an untracked finger is ignored, and cancel() forgets the stroke.
  CHECK_FALSE(tracker.up(9, {0.0F, 0.0F}, 0, kDensity).has_value());
  tracker.down(3, {0.0F, 0.0F}, 0, TouchTarget::BesideSheet, kDensity);
  tracker.cancel();
  CHECK_FALSE(tracker.up(3, {0.0F, 0.0F}, kMs, kDensity).has_value());
  tracker.down(4, {0.0F, 0.0F}, 0, TouchTarget::BesideSheet, kDensity);
  CHECK(tracker.up(4, {0.0F, 0.0F}, kMs, kDensity) == Gesture::Tap);
}

TEST_CASE("taps reveal, trigger, and hide the touch overlay", "[android]") {
  Rig rig;
  const ui::UiState& state = rig.controller.state();
  REQUIRE_FALSE(state.overlay_visible());

  // A tap anywhere on the pure visualization only reveals the overlay.
  const std::string first = rig.current_id();
  apply_gesture(rig.controller, Gesture::Tap, {540.0F, 1200.0F});
  CHECK(state.overlay_visible());
  CHECK(rig.current_id() == first);

  // A tap on Next switches the preset and keeps the overlay up.
  apply_gesture(rig.controller, Gesture::Tap, widget_center(rig.controller, "next"));
  CHECK(rig.current_id() != first);
  CHECK(state.overlay_visible());

  apply_gesture(rig.controller, Gesture::Tap, widget_center(rig.controller, "prev"));
  CHECK(rig.current_id() == first);

  apply_gesture(rig.controller, Gesture::Tap, widget_center(rig.controller, "play_pause_lock"));
  CHECK(state.locked);

  // It still auto-hides after 5 s.
  rig.controller.tick(5.1);
  CHECK_FALSE(state.overlay_visible());

  // A tap on the visualization while the overlay is up hides it at once.
  apply_gesture(rig.controller, Gesture::Tap, {540.0F, 1200.0F});
  REQUIRE(state.overlay_visible());
  apply_gesture(rig.controller, Gesture::Tap, {540.0F, 1200.0F});
  CHECK_FALSE(state.overlay_visible());
}

TEST_CASE("swipes change presets without revealing the overlay", "[android]") {
  Rig rig;
  const std::string first = rig.current_id();
  apply_gesture(rig.controller, Gesture::SwipeLeft, {});
  const std::string second = rig.current_id();
  CHECK(second != first);
  CHECK_FALSE(rig.controller.state().overlay_visible());
  apply_gesture(rig.controller, Gesture::SwipeRight, {});
  CHECK(rig.current_id() == first);
  apply_gesture(rig.controller, Gesture::None, {});
  CHECK(rig.current_id() == first);
}

TEST_CASE("TouchTracker disambiguates library drag-scroll from card tap-to-select and adds "
          "deterministic momentum",
          "[android]") {
  std::vector<core::PresetMetadata> many;
  many.reserve(32);
  for (int i = 0; i < 32; ++i) {
    const std::string idx = std::to_string(i);
    many.push_back({.id = "m" + idx,
                    .name = "Mobile Preset " + idx,
                    .path = "m" + idx + ".milk",
                    .tier = core::PresetTier::TvSafe});
  }
  ports::FixedClock clock;
  contract::NullVisualizerEngine engine;
  shell::BuiltinPresetRepository repository(many);
  app::Session session(clock, nullptr, &engine, &repository);
  session.start();
  session.tick({0, 1080, 2400});

  Controller controller;
  controller.set_viewport(ui::mobile_viewport());
  controller.set_input_mode(ui::InputMode::Touch);
  controller.bind_session(&session);

  // Open the controls and the library.
  apply_gesture(controller, Gesture::Tap, {540.0F, 1200.0F});
  apply_gesture(controller, Gesture::Tap, widget_center(controller, "presets_drawer"));
  REQUIRE(controller.state().screen == ui::UiScreen::Library);
  REQUIRE(controller.state().visuals.size() == 32);

  // Scroll back to top if opening centered on a later preset.
  controller.scroll_library(-100000.0F);
  const std::string initial_preset = session.director().current_preset()->name;
  const TouchPoint start = widget_center(controller, "library_card_2");
  REQUIRE(controller.is_point_in_library(start.x, start.y));

  // 1. Vertical drag inside the library past threshold (10dp * 3.0 = 30px) enters drag-scroll,
  // emits continuous scroll deltas, suppresses tap-to-select, and starts momentum on lift.
  TouchTracker tracker;
  REQUIRE(touch_target(controller, start) == TouchTarget::Library);
  tracker.down(1, start, 0, TouchTarget::Library, kDensity);
  // Small initial jitter (12px < 30px) does not start scrolling yet.
  CHECK(tracker.motion(1, {start.x, start.y - 12.0F}, 16 * kMs, kDensity).dy == 0.0F);
  CHECK_FALSE(tracker.is_dragging_library());

  // Dragging upward by 200px scrolls down the grid.
  const float delta1 = tracker.motion(1, {start.x, start.y - 200.0F}, 32 * kMs, kDensity).dy;
  CHECK(delta1 == 200.0F);
  CHECK(tracker.is_dragging_library());
  controller.scroll_library(delta1);
  CHECK(controller.state().library_scroll_offset == 200.0F);

  // Continuing drag by another 300px accumulates scroll offset smoothly.
  const float delta2 = tracker.motion(1, {start.x, start.y - 500.0F}, 48 * kMs, kDensity).dy;
  CHECK(delta2 == 300.0F);
  controller.scroll_library(delta2);
  CHECK(controller.state().library_scroll_offset == 500.0F);

  // Lift immediately: tap-to-select stays suppressed and momentum begins.
  const std::optional<Gesture> drag_up =
      tracker.up(1, {start.x, start.y - 500.0F}, 48 * kMs, kDensity);
  REQUIRE(drag_up.has_value());
  CHECK(*drag_up == Gesture::None);
  CHECK_FALSE(tracker.is_dragging_library());
  CHECK(tracker.has_momentum());
  apply_gesture(controller, *drag_up, {start.x, start.y - 500.0F});
  CHECK(session.director().current_preset()->name == initial_preset);

  // Momentum runs deterministically from frame timestamps.
  const float m1 = tracker.take_momentum_scroll(64 * kMs, kDensity).dy;
  const float m2 = tracker.take_momentum_scroll(80 * kMs, kDensity).dy;
  CHECK(m1 > 0.0F);
  CHECK(m2 > 0.0F);
  CHECK(m2 < m1); // Decelerates.
  controller.scroll_library(m1 + m2);
  CHECK(controller.state().library_scroll_offset > 500.0F);

  // Replaying the exact same event timestamps yields bit-identical momentum deltas.
  TouchTracker replay;
  replay.down(1, start, 0, TouchTarget::Library, kDensity);
  (void)replay.motion(1, {start.x, start.y - 12.0F}, 16 * kMs, kDensity);
  (void)replay.motion(1, {start.x, start.y - 200.0F}, 32 * kMs, kDensity);
  (void)replay.motion(1, {start.x, start.y - 500.0F}, 48 * kMs, kDensity);
  (void)replay.up(1, {start.x, start.y - 500.0F}, 48 * kMs, kDensity);
  CHECK(replay.take_momentum_scroll(64 * kMs, kDensity).dy == m1);
  CHECK(replay.take_momentum_scroll(80 * kMs, kDensity).dy == m2);

  // Holding still past the velocity window before lifting yields zero momentum.
  TouchTracker paused_drag;
  paused_drag.down(1, start, 0, TouchTarget::Library, kDensity);
  (void)paused_drag.motion(1, {start.x, start.y - 200.0F}, 32 * kMs, kDensity);
  (void)paused_drag.up(1, {start.x, start.y - 200.0F}, 250 * kMs, kDensity);
  CHECK_FALSE(paused_drag.has_momentum());

  // 2. A short tap (below drag threshold) inside the scrolled library selects the exact card.
  const TouchPoint tap_target = widget_center(controller, "library_card_8");
  const std::string expected_name = controller.state().visuals[8].title;
  tracker.down(2, tap_target, 300 * kMs, touch_target(controller, tap_target), kDensity);
  CHECK(tracker.motion(2, {tap_target.x + 4.0F, tap_target.y + 10.0F}, 350 * kMs, kDensity).dy ==
        0.0F);
  CHECK_FALSE(tracker.is_dragging_library());
  const std::optional<Gesture> tap_up =
      tracker.up(2, {tap_target.x + 4.0F, tap_target.y + 10.0F}, 420 * kMs, kDensity);
  REQUIRE(tap_up.has_value());
  CHECK(*tap_up == Gesture::Tap);
  apply_gesture(controller, *tap_up, {tap_target.x + 4.0F, tap_target.y + 10.0F});
  CHECK(session.director().current_preset()->name == expected_name);

  // 3. Motion starting outside the library never emits scroll deltas.
  tracker.down(3, {540.0F, 100.0F}, 0, TouchTarget::BesideSheet, kDensity);
  CHECK(tracker.motion(3, {540.0F, 500.0F}, 50 * kMs, kDensity).dy == 0.0F);
  CHECK_FALSE(tracker.is_dragging_library());
  CHECK(tracker.up(3, {540.0F, 500.0F}, 200 * kMs, kDensity) == Gesture::None);

  // 4. Second finger cancels an active library drag cleanly.
  tracker.down(4, start, 0, TouchTarget::Library, kDensity);
  CHECK(tracker.motion(4, {start.x, start.y - 100.0F}, 20 * kMs, kDensity).dy == 100.0F);
  CHECK(tracker.is_dragging_library());
  tracker.down(5, {start.x + 50.0F, start.y}, 50 * kMs, TouchTarget::Library, kDensity);
  CHECK_FALSE(tracker.is_dragging_library());
  CHECK(tracker.motion(4, {start.x, start.y - 200.0F}, 70 * kMs, kDensity).dy == 0.0F);
  CHECK_FALSE(tracker.up(5, {start.x + 50.0F, start.y}, 80 * kMs, kDensity).has_value());
  CHECK(tracker.up(4, {start.x, start.y - 200.0F}, 90 * kMs, kDensity) == Gesture::None);
  CHECK_FALSE(tracker.has_momentum());

  // 5. Horizontal drag on the chip strip scrolls chips horizontally.
  TouchTracker chip_tracker;
  chip_tracker.down(6, {200.0F, 260.0F}, 0, TouchTarget::LibraryChips, kDensity);
  const hosts::android::ScrollDelta chip_delta =
      chip_tracker.motion(6, {80.0F, 262.0F}, 32 * kMs, kDensity);
  CHECK(chip_delta.dx == 120.0F);
  CHECK(chip_delta.dy == 0.0F);
  CHECK(chip_tracker.is_dragging_chips());
}

TEST_CASE("a tap on the visual acts after the double tap window", "[android]") {
  Fingers f;
  f.tap(kVisual);
  CHECK(f.screen() == ui::UiScreen::None);
  f.wait(260); // Still time for a second tap.
  CHECK(f.screen() == ui::UiScreen::None);
  f.wait(1);
  CHECK(f.screen() == ui::UiScreen::Controls);
  f.wait(500); // It acts once.
  CHECK(f.screen() == ui::UiScreen::Controls);

  // Hiding waits too.
  f.tap(kVisual);
  CHECK(f.screen() == ui::UiScreen::Controls);
  f.wait(261);
  CHECK(f.screen() == ui::UiScreen::None);
}

TEST_CASE("a double tap likes and never removes a like", "[android]") {
  Fingers f;
  REQUIRE_FALSE(f.liked());
  for (int i = 0; i < 2; ++i) {
    f.tap(kVisual);
    f.now_ms += 100;
    f.tap(kVisual);
    f.wait(1000);
    CHECK(f.liked());
    CHECK(f.screen() == ui::UiScreen::None); // Nor does it show the controls.
  }

  // With the controls up it likes and leaves them up.
  f.rig.controller.dispatch(ui::UiAction::NextPreset);
  f.rig.controller.dispatch(ui::UiAction::ShowOverlay);
  REQUIRE_FALSE(f.liked());
  f.tap(kVisual);
  f.tap(kVisual);
  f.wait(1000);
  CHECK(f.liked());
  CHECK(f.screen() == ui::UiScreen::Controls);
}

TEST_CASE("the second tap has to be within 260 ms and 48 dp", "[android]") {
  SECTION("at both limits it doubles, even when the finger stays down past the window") {
    Fingers f;
    f.tap(kVisual);
    f.now_ms += 260;
    f.down({kVisual.x + 144.0F, kVisual.y});
    f.wait(200);
    CHECK(f.screen() == ui::UiScreen::None);
    f.up({kVisual.x + 144.0F, kVisual.y});
    CHECK(f.liked());
    CHECK(f.screen() == ui::UiScreen::None);
  }
  SECTION("too late: two single taps") {
    Fingers f;
    f.tap(kVisual);
    f.now_ms += 261; // No frame in between: the event time alone decides.
    f.down(kVisual);
    CHECK(f.screen() == ui::UiScreen::Controls);
    f.now_ms += 50;
    f.up(kVisual);
    f.wait(261);
    CHECK(f.screen() == ui::UiScreen::None);
    CHECK_FALSE(f.liked());
  }
  SECTION("too far: two single taps") {
    Fingers f;
    const TouchPoint far{kVisual.x + 145.0F, kVisual.y};
    f.tap(kVisual);
    f.down(far);
    CHECK(f.screen() == ui::UiScreen::Controls);
    f.now_ms += 50;
    f.up(far);
    CHECK(f.screen() == ui::UiScreen::Controls);
    f.wait(261);
    CHECK(f.screen() == ui::UiScreen::None);
    CHECK_FALSE(f.liked());
  }
}

TEST_CASE("buttons and the visual beside a panel react at once", "[android]") {
  Fingers f;
  f.rig.controller.dispatch(ui::UiAction::ShowOverlay);
  const TouchPoint next = widget_center(f.rig.controller, "next");
  REQUIRE(touch_target(f.rig.controller, next) == TouchTarget::Panel);
  REQUIRE(touch_target(f.rig.controller, kVisual) == TouchTarget::Visual);

  // A double tap on a button is two presses and no like.
  const std::string first = f.rig.current_id();
  f.tap(next);
  CHECK(f.rig.current_id() != first);
  const std::string second = f.rig.current_id();
  f.tap(next);
  CHECK(f.rig.current_id() != second);
  CHECK_FALSE(f.liked());

  // A button pressed right after a tap on the visual is still on screen to be pressed.
  f.tap(kVisual);
  f.tap(next);
  f.wait(1000);
  CHECK(f.screen() == ui::UiScreen::Controls);

  // A sheet closes at once on a tap on the visual above it.
  f.rig.controller.set_viewport({"tablet", 2400, 1600, 2.0F, false});
  f.rig.controller.dispatch(ui::UiAction::OpenScreen, {.screen = ui::UiScreen::Library});
  const TouchPoint beside{100.0F, 300.0F};
  REQUIRE(touch_target(f.rig.controller, beside) == TouchTarget::BesideSheet);
  f.tap(beside);
  CHECK(f.screen() == ui::UiScreen::Controls);
}

TEST_CASE("a tap above the library's drawer closes it at once", "[android][library]") {
  Fingers f;
  Controller& controller = f.rig.controller;
  controller.dispatch(ui::UiAction::OpenScreen, {.screen = ui::UiScreen::Library});
  const TouchPoint above{540.0F, 300.0F};
  const TouchPoint handle = widget_center(controller, "drawer_handle");
  CHECK(touch_target(controller, above) == TouchTarget::BesideSheet);
  CHECK(touch_target(controller, handle) == TouchTarget::Library);
  CHECK(touch_target(controller, {540.0F, 1500.0F}) == TouchTarget::Library);
  f.tap(handle);
  CHECK(f.screen() == ui::UiScreen::Library);
  f.tap(above);
  CHECK(f.screen() == ui::UiScreen::Controls);
}

namespace {

constexpr float kSlop = 30.0F; // 10 dp.

std::vector<core::PresetMetadata> many_presets() {
  std::vector<core::PresetMetadata> presets;
  for (int i = 0; i < 40; ++i) {
    const std::string id = "m" + std::to_string(i);
    presets.push_back({.id = id, .name = id, .path = id, .tier = core::PresetTier::TvSafe});
  }
  return presets;
}

// The library's drawer on a phone, open and at rest, with more visuals than fit. 1800 px high.
struct DrawerFingers : Fingers {
  Controller& controller = rig.controller;
  std::string playing;

  explicit DrawerFingers(const ui::Viewport& viewport = ui::mobile_viewport())
      : Fingers{.rig = Rig(many_presets())} {
    controller.set_viewport(viewport);
    open();
    playing = rig.current_id();
  }
  void open() {
    controller.dispatch(ui::UiAction::OpenScreen, {.screen = ui::UiScreen::Library});
    controller.scroll_library(-100000.0F);
    controller.tick(0.3);
  }
  // Moves the finger there in steps of 10 ms, too slowly at the end to fling.
  void drag_to(TouchPoint& at, float y) {
    const float step = (y - at.y) / 10.0F;
    for (int i = 0; i < 10; ++i) {
      at.y += step;
      now_ms += 10;
      move(at);
    }
    now_ms += 200;
  }
  // How far the drawer is drawn below its place.
  [[nodiscard]] float offset() const {
    const ui::UiState& state = rig.controller.state();
    return ui::reveal_of(ui::panel_surface(ui::UiScreen::Library), state.reveals,
                         rig.controller.layout().draw_list)
        .offset;
  }
  [[nodiscard]] float scrolled() const {
    return rig.controller.state().library_scroll_offset;
  }
};

constexpr TouchPoint kGrid{300.0F, 1300.0F}; // On a card.

} // namespace

TEST_CASE("the library's drawer follows a finger from the top of the list", "[android][library]") {
  DrawerFingers f;
  const std::uint64_t revision = f.controller.revision();
  TouchPoint at = kGrid;
  f.down(at);
  at.y += kSlop - 1.0F; // Still a tap that slips.
  f.move(at);
  CHECK(f.offset() == 0.0F);
  at.y += 2.0F; // Past the slop it starts to move from where it is.
  f.move(at);
  CHECK(f.offset() == 1.0F);
  at.y += 500.0F;
  f.move(at);
  CHECK(f.offset() == 501.0F);
  f.controller.tick(0.1); // It waits for the finger.
  CHECK(f.offset() == 501.0F);
  at.y -= 300.0F; // Back up with the finger, to its place and no further.
  f.move(at);
  CHECK(f.offset() == 201.0F);
  at.y -= 400.0F;
  f.move(at);
  CHECK(f.offset() == 0.0F);
  CHECK(f.scrolled() == 0.0F);
  at.y = kGrid.y + kSlop + 1750.0F; // Nearly out of sight it still follows.
  f.move(at);
  CHECK(f.offset() == 1750.0F);
  CHECK(f.controller.revision() == revision); // No new layout.
  CHECK(f.screen() == ui::UiScreen::Library);
}

TEST_CASE("a drawer let go goes on from where the finger left it", "[android][library]") {
  DrawerFingers f;
  TouchPoint at = kGrid;
  f.down(at);
  SECTION("past a third of its height it closes") {
    f.drag_to(at, kGrid.y + kSlop + 610.0F);
    f.up(at);
    CHECK(f.screen() == ui::UiScreen::Controls);
    CHECK(f.offset() == 610.0F);
    f.controller.tick(0.02);
    CHECK(f.offset() > 610.0F);
    CHECK(f.offset() < 1800.0F);
    CHECK(f.controller.state().has_leaving());
    f.controller.tick(0.3);
    CHECK_FALSE(f.controller.state().has_leaving());
  }
  SECTION("before that it springs back") {
    f.drag_to(at, kGrid.y + kSlop + 590.0F);
    f.up(at);
    CHECK(f.offset() == 590.0F);
    f.controller.tick(0.02);
    CHECK(f.offset() < 590.0F);
    CHECK(f.offset() > 0.0F);
    f.controller.tick(0.3);
    CHECK(f.offset() == 0.0F);
    CHECK(f.screen() == ui::UiScreen::Library);
  }
  SECTION("a short fling down closes it, also after the finger rested") {
    f.now_ms += 700;
    for (int i = 0; i < 6; ++i) { // 1500 px/s, 500 dp/s.
      f.now_ms += 10;
      at.y += 15.0F;
      f.move(at);
    }
    f.up(at);
    CHECK(f.screen() == ui::UiScreen::Controls);
  }
  SECTION("a fling up opens it again, from the very bottom without a jump") {
    f.drag_to(at, kGrid.y + kSlop + 1790.0F);
    for (int i = 0; i < 2; ++i) {
      f.now_ms += 10;
      at.y -= 20.0F;
      f.move(at);
    }
    f.up(at);
    CHECK(f.screen() == ui::UiScreen::Library);
    CHECK(f.offset() == 1750.0F);
    f.controller.tick(0.3);
    CHECK(f.offset() == 0.0F);
  }
  CHECK_FALSE(f.tracker.has_momentum());
  CHECK(f.rig.current_id() == f.playing); // No drag chose a card.
}

TEST_CASE("a finger takes the drawer on its way without a jump", "[android][library]") {
  DrawerFingers f;
  TouchPoint at = kGrid;
  f.down(at);
  f.drag_to(at, kGrid.y + kSlop + 500.0F);
  f.up(at);
  f.controller.tick(0.02);
  const float moving = f.offset();
  REQUIRE(moving > 100.0F);
  at = kGrid;
  f.down(at);
  at.y += kSlop;
  f.move(at);
  CHECK(f.offset() == moving);
  at.y += 40.0F;
  f.move(at);
  CHECK(f.offset() == moving + 40.0F);

  // Sideways first, then down: it starts where the finger turns.
  f.tracker.cancel();
  f.controller.release_drawer(false);
  f.controller.tick(0.3);
  f.down(kGrid);
  f.move({kGrid.x + 200.0F, kGrid.y + 150.0F});
  f.move({kGrid.x + 200.0F, kGrid.y + 201.0F});
  CHECK(f.offset() == 51.0F);
}

TEST_CASE("a drag that begins lower in the list only scrolls", "[android][library]") {
  DrawerFingers f;
  f.controller.scroll_library(300.0F);
  TouchPoint at = kGrid;
  f.down(at);
  f.drag_to(at, kGrid.y + 900.0F); // Far past the top.
  CHECK(f.scrolled() == 0.0F);
  CHECK(f.offset() == 0.0F);
  f.up(at);
  CHECK(f.screen() == ui::UiScreen::Library);

  // Momentum that reaches the top stops there.
  f.controller.scroll_library(300.0F);
  at = kGrid;
  f.down(at);
  for (int i = 0; i < 5; ++i) {
    f.now_ms += 10;
    at.y += 50.0F;
    f.move(at);
  }
  f.up(at);
  REQUIRE(f.tracker.has_momentum());
  for (int i = 0; i < 60; ++i) {
    f.wait(16);
    f.controller.tick(0.016);
    CHECK(f.offset() == 0.0F);
  }
  CHECK(f.scrolled() == 0.0F);
  CHECK(f.screen() == ui::UiScreen::Library);

  // From the top, a drag that sets out upwards scrolls, also on its way back.
  at = kGrid;
  f.down(at);
  f.drag_to(at, kGrid.y - 200.0F);
  CHECK(f.scrolled() == Catch::Approx(200.0F));
  f.drag_to(at, kGrid.y + 700.0F);
  CHECK(f.scrolled() == 0.0F);
  CHECK(f.offset() == 0.0F);
  f.up(at);
  CHECK(f.screen() == ui::UiScreen::Library);
  CHECK(f.rig.current_id() == f.playing);
}

TEST_CASE("the drawer's header pulls it at any scroll position", "[android][library]") {
  for (const char* const id : {"drawer_handle", "library_header", "close", "library_chip_calm"}) {
    INFO(id);
    DrawerFingers f;
    f.controller.scroll_library(500.0F);
    const TouchPoint from = widget_center(f.controller, id);
    TouchPoint at = from;
    f.down(at);
    f.drag_to(at, from.y + kSlop + 300.0F);
    CHECK(f.offset() == 300.0F);
    CHECK(f.scrolled() == 500.0F);
    f.up(at); // Not a tap on what is there.
    f.controller.tick(0.3);
    CHECK(f.screen() == ui::UiScreen::Library);
    CHECK(f.controller.state().library_filter == ui::LibraryFilter::All);

    at = from;
    f.down(at);
    f.drag_to(at, from.y + kSlop + 700.0F);
    f.up(at);
    CHECK(f.screen() == ui::UiScreen::Controls);
  }
}

TEST_CASE("Close and the chips keep their taps, and the chips their scroll", "[android][library]") {
  DrawerFingers f(ui::large_text_phone_viewport());
  const ui::LibraryScrollInfo scroll = f.controller.layout().library_scroll;
  REQUIRE(scroll.chips_max_scroll > 100.0F);
  TouchPoint at{scroll.chips_rect.x + 400.0F, scroll.chips_rect.y + 20.0F};
  f.down(at);
  at.x -= 100.0F;
  at.y += 40.0F;
  f.move(at);
  at.y += 300.0F; // Once sideways, it stays sideways.
  f.move(at);
  CHECK(f.controller.state().library_chip_scroll_offset == 100.0F);
  CHECK(f.offset() == 0.0F);
  f.now_ms += 200;
  f.up(at);

  f.tap(widget_center(f.controller, "library_chip_liked"));
  CHECK(f.controller.state().library_filter == ui::LibraryFilter::Liked);
  f.tap(widget_center(f.controller, "close"));
  CHECK(f.screen() == ui::UiScreen::Controls);
}

TEST_CASE("the drawer closes from the Hidden list whether it is long, short, or empty",
          "[android][library][hidden]") {
  for (const std::size_t hidden : {std::size_t{0}, std::size_t{1}, std::size_t{20}}) {
    INFO("hidden=" << hidden);
    DrawerFingers f;
    std::vector<std::string> ids;
    for (const ui::VisualItem& visual : f.controller.state().visuals) {
      if (ids.size() < hidden && visual.id != f.playing) {
        ids.push_back(visual.id);
      }
    }
    REQUIRE(ids.size() == hidden);
    f.rig.session.library().hide(ids);
    f.controller.dispatch(ui::UiAction::SetLibraryFilter, {.filter = ui::LibraryFilter::Hidden});
    f.controller.tick(0.3);
    const bool scrolls = f.controller.layout().library_scroll.max_scroll > 0.0F;
    CHECK(scrolls == (hidden == 20U));

    // A drag that begins on Restore all or on a card is no tap on it.
    std::vector<TouchPoint> starts{kGrid};
    if (hidden > 0U) {
      starts.push_back(widget_center(f.controller, "library_restore_all"));
    }
    for (const TouchPoint from : starts) {
      TouchPoint at = from;
      f.down(at);
      f.drag_to(at, from.y + kSlop + 300.0F);
      CHECK(f.offset() == 300.0F);
      f.up(at);
      f.controller.tick(0.3);
      REQUIRE(f.screen() == ui::UiScreen::Library);
      CHECK(f.rig.session.library().hidden_count() == hidden);
    }
    if (scrolls) {
      f.controller.scroll_library(200.0F);
      CHECK_FALSE(f.controller.can_pull_drawer(kGrid.x, kGrid.y));
      f.controller.scroll_library(-200.0F);
    }
    TouchPoint at = kGrid;
    f.down(at);
    f.drag_to(at, kGrid.y + kSlop + 700.0F);
    f.up(at);
    CHECK(f.screen() == ui::UiScreen::Controls);
    CHECK(f.rig.session.library().hidden_count() == hidden);
  }
}

TEST_CASE("a pull of the drawer that is cut short leaves the library open", "[android][library]") {
  DrawerFingers f;
  TouchPoint at = kGrid;
  f.down(at);
  f.drag_to(at, kGrid.y + kSlop + 900.0F);
  REQUIRE(f.offset() == 900.0F);
  SECTION("by a second finger") {
    f.down({800.0F, 1500.0F}, false, 2);
    CHECK(f.offset() == 900.0F);
    f.move({at.x, at.y + 100.0F});
    f.controller.tick(0.3);
    CHECK(f.offset() == 0.0F);
    f.up(at);
    f.up({800.0F, 1500.0F}, 2);
  }
  SECTION("by Android, or because the app leaves the screen") {
    touch_cancel(f.controller, f.tracker);
    CHECK(f.offset() == 900.0F);
    f.up(at); // Arrives late, if at all.
  }
  SECTION("by a rotation") {
    f.controller.set_viewport(ui::landscape_phone_viewport());
    CHECK(f.controller.state().reveals[ui::panel_surface(ui::UiScreen::Library)] == 1.0F);
    f.move({at.x, at.y + 100.0F});
    f.controller.set_viewport(ui::mobile_viewport());
    f.move({at.x, at.y + 200.0F}); // The rest of the stroke does nothing.
    CHECK(f.offset() == 0.0F);
    f.up(at);
  }
  CHECK(f.screen() == ui::UiScreen::Library);
  f.controller.tick(0.3);
  CHECK(f.offset() == 0.0F);
  CHECK(f.rig.current_id() == f.playing);

  // The next one works again.
  at = kGrid;
  f.down(at);
  f.drag_to(at, kGrid.y + kSlop + 900.0F);
  f.up(at);
  CHECK(f.screen() == ui::UiScreen::Controls);
}

TEST_CASE("Back while a finger holds the drawer closes it from there", "[android][library]") {
  DrawerFingers f;
  TouchPoint at = kGrid;
  f.down(at);
  f.drag_to(at, kGrid.y + kSlop + 400.0F);
  f.controller.handle_key(shell::Key::Escape);
  CHECK(f.screen() == ui::UiScreen::Controls);
  CHECK(f.offset() == 400.0F);
  // Opened again at once, it comes up from there and the old stroke has no say.
  f.controller.dispatch(ui::UiAction::OpenScreen, {.screen = ui::UiScreen::Library});
  f.move({at.x, at.y + 300.0F});
  CHECK(f.offset() == 400.0F);
  f.up(at);
  f.controller.tick(0.3);
  CHECK(f.offset() == 0.0F);
  CHECK(f.screen() == ui::UiScreen::Library);
}

TEST_CASE("a pull from Android's gesture area does not move the drawer", "[android][library]") {
  DrawerFingers f;
  for (const TouchPoint from : {TouchPoint{10.0F, 1000.0F}, TouchPoint{540.0F, 2390.0F}}) {
    f.down(from, true);
    f.now_ms += 20;
    f.move({from.x, from.y + 700.0F});
    CHECK(f.offset() == 0.0F);
    f.up({from.x, from.y + 700.0F});
    CHECK(f.screen() == ui::UiScreen::Library);
  }
}

TEST_CASE("with reduced motion the drawer follows the finger and settles at once",
          "[android][library]") {
  ui::Viewport viewport = ui::mobile_viewport();
  viewport.reduced_motion = true;
  DrawerFingers f(viewport);
  TouchPoint at = kGrid;
  f.down(at);
  f.drag_to(at, kGrid.y + kSlop + 300.0F);
  f.controller.tick(0.016);
  CHECK(f.offset() == 300.0F);
  f.up(at);
  CHECK(f.offset() == 0.0F);
  CHECK(f.screen() == ui::UiScreen::Library);

  at = kGrid;
  f.down(at);
  f.drag_to(at, kGrid.y + kSlop + 900.0F);
  f.up(at);
  CHECK(f.screen() == ui::UiScreen::Controls);
  CHECK_FALSE(f.controller.state().has_leaving());
}

namespace {

constexpr std::array<ui::UiScreen, 6> kDrawerScreens{
    ui::UiScreen::Library,     ui::UiScreen::Mood,  ui::UiScreen::Settings,
    ui::UiScreen::SoundSource, ui::UiScreen::About, ui::UiScreen::License};

std::shared_ptr<const ui::AppInfo> long_license() {
  ui::AppInfo info{.version = "1.2.0"};
  std::string text;
  for (int i = 0; i < 80; ++i) {
    text += "Everyone is permitted to copy and distribute verbatim copies of this license.\n\n";
  }
  info.licenses.push_back({.title = ui::words::kLicense,
                           .about = ui::words::kLicense,
                           .text = std::make_shared<const ui::LongText>(text)});
  return std::make_shared<const ui::AppInfo>(std::move(info));
}

// Any drawer, opened the way a user gets there, at rest.
struct SheetFingers : DrawerFingers {
  explicit SheetFingers(ui::UiScreen screen, const ui::Viewport& viewport = ui::mobile_viewport())
      : DrawerFingers(viewport) {
    controller.set_microphone_supported(true);
    controller.set_app_info(long_license());
    controller.dispatch(ui::UiAction::CloseScreen);
    const auto go = [this](ui::UiScreen next) {
      controller.dispatch(ui::UiAction::OpenScreen, {.screen = next});
      controller.tick(0.3);
      REQUIRE(this->screen() == next);
    };
    if (screen != ui::UiScreen::Library) {
      go(ui::UiScreen::Settings);
    }
    if (screen == ui::UiScreen::License) {
      go(ui::UiScreen::About);
    }
    if (screen != ui::UiScreen::Settings) {
      go(screen);
    }
    controller.scroll_library(-100000.0F);
  }
  [[nodiscard]] float position() const {
    const ui::UiState& state = controller.state();
    return ui::reveal_of(ui::panel_surface(state.screen), state.reveals,
                         controller.layout().draw_list)
        .offset;
  }
  [[nodiscard]] float list_offset() const {
    const ui::LayoutResult layout = controller.layout();
    return layout.library_scroll.open ? layout.library_scroll.scroll_offset
                                      : layout.settings_scroll.scroll_offset;
  }
};

// Where Close and Back lead from a sheet that was opened from Settings or About.
ui::UiScreen parent_of(ui::UiScreen screen) {
  return screen == ui::UiScreen::License    ? ui::UiScreen::About
         : screen == ui::UiScreen::Library  ? ui::UiScreen::Controls
         : screen == ui::UiScreen::Settings ? ui::UiScreen::Controls
                                            : ui::UiScreen::Settings;
}

} // namespace

TEST_CASE("every sheet is pulled by one set of rules on every touch screen", "[android][drawer]") {
  for (ui::Viewport viewport :
       {ui::mobile_viewport(), ui::landscape_phone_viewport(), ui::foldable_viewport(),
        ui::tablet_viewport(), ui::landscape_tablet_viewport(),
        ui::Viewport{"phone_half", 1080, 1200, 3.0F, false}}) {
    for (const ui::UiScreen screen : kDrawerScreens) {
      INFO(viewport.name << " screen=" << static_cast<int>(screen));
      SheetFingers f(screen, viewport);
      const ui::Rect drawer = f.controller.layout().drawer_rect;
      REQUIRE(drawer.h > 0.0F);
      const TouchPoint header{drawer.w * 0.5F, drawer.y + 20.0F};
      const TouchPoint body{drawer.w * 0.5F, drawer.y + drawer.h * 0.5F};

      for (const TouchPoint from : {header, body}) {
        // It follows the finger, down and up, and springs back before a third of its height.
        TouchPoint at = from;
        f.down(at);
        f.drag_to(at, from.y + kSlop + drawer.h * 0.3F);
        CHECK(f.position() == Catch::Approx(drawer.h * 0.3F).margin(1.0F));
        CHECK(f.list_offset() == 0.0F);
        f.drag_to(at, from.y + kSlop + drawer.h * 0.1F);
        CHECK(f.position() == Catch::Approx(drawer.h * 0.1F).margin(1.0F));
        f.up(at);
        f.controller.tick(0.3);
        CHECK(f.position() == 0.0F);
        REQUIRE(f.screen() == screen);
      }

      // Inside a scrolled list a drag only scrolls.
      if (f.controller.layout().settings_scroll.max_scroll > 100.0F) {
        f.controller.scroll_settings(100.0F);
        CHECK(f.controller.can_pull_drawer(header.x, header.y));
        CHECK_FALSE(f.controller.can_pull_drawer(body.x, body.y));
        TouchPoint at = body;
        f.down(at);
        f.drag_to(at, body.y + 60.0F);
        CHECK(f.position() == 0.0F);
        CHECK(f.list_offset() == Catch::Approx(40.0F));
        f.drag_to(at, body.y + 300.0F);
        CHECK(f.position() == 0.0F);
        f.up(at);
        CHECK(f.list_offset() == 0.0F);
        REQUIRE(f.screen() == screen);
      }

      // Past a third, a drag does the same as Close.
      TouchPoint at = body;
      f.down(at);
      f.drag_to(at, body.y + kSlop + drawer.h * 0.4F);
      f.up(at);
      CHECK(f.screen() == parent_of(screen));
      CHECK(f.rig.current_id() == f.playing);
    }
  }
}

TEST_CASE("every drawer closes with a fling, a tap above it, Close, and Back",
          "[android][drawer]") {
  for (const ui::UiScreen screen : kDrawerScreens) {
    INFO("screen=" << static_cast<int>(screen));
    {
      SheetFingers f(screen);
      const ui::Rect drawer = f.controller.layout().drawer_rect;
      TouchPoint at{540.0F, drawer.y + 40.0F};
      f.down(at);
      for (int i = 0; i < 6; ++i) { // 1500 px/s, 500 dp/s.
        f.now_ms += 10;
        at.y += 15.0F;
        f.move(at);
      }
      f.up(at);
      CHECK(f.screen() == parent_of(screen));
    }
    {
      SheetFingers f(screen);
      f.tap({540.0F, 200.0F});
      CHECK(f.screen() == parent_of(screen));
    }
    {
      SheetFingers f(screen);
      f.tap(widget_center(f.controller, "close"));
      CHECK(f.screen() == parent_of(screen));
    }
    {
      SheetFingers f(screen);
      f.controller.handle_key(shell::Key::Escape);
      CHECK(f.screen() == parent_of(screen));
    }
  }
}

TEST_CASE("the bass slider keeps its sideways drag inside the drawer", "[android][drawer]") {
  SheetFingers f(ui::UiScreen::Settings);
  const ui::Rect slider = f.controller.layout().settings_scroll.bass_slider_rect;
  const TouchPoint from{slider.x + slider.w * 0.5F, slider.y + slider.h * 0.5F};
  REQUIRE(touch_target(f.controller, from) == TouchTarget::SettingsSlider);
  REQUIRE(f.controller.settings().bass_reaction_percent == 100);

  TouchPoint at = from;
  f.down(at);
  for (int i = 0; i < 10; ++i) { // Sideways, and a little down.
    at.x += slider.w * 0.04F;
    at.y += 10.0F;
    f.now_ms += 10;
    f.move(at);
    CHECK(f.position() == 0.0F);
  }
  f.up(at);
  const int moved = f.controller.settings().bass_reaction_percent;
  CHECK(moved > 150);
  CHECK(f.screen() == ui::UiScreen::Settings);

  // Downwards, and a little sideways, it pulls the drawer and leaves the value alone.
  at = from;
  f.down(at);
  for (int i = 0; i < 10; ++i) {
    at.x += 6.0F;
    at.y += 80.0F;
    f.now_ms += 10;
    f.move(at);
  }
  CHECK(f.position() > 700.0F);
  f.now_ms += 200;
  f.up(at);
  CHECK(f.controller.settings().bass_reaction_percent == moved);
  CHECK(f.screen() == ui::UiScreen::Controls);
}

namespace {

constexpr float kControlsSlop = 72.0F; // 24 dp, the tap slop: a slipping tap still presses.

// The controls, open and at rest.
struct ControlsFingers : Fingers {
  Controller& controller = rig.controller;
  std::string playing = rig.current_id();

  explicit ControlsFingers(const ui::Viewport& viewport = ui::mobile_viewport()) {
    controller.set_viewport(viewport);
    open();
  }
  void open() {
    controller.dispatch(ui::UiAction::ShowOverlay);
    controller.tick(0.3);
  }
  // Moves the finger there in steps of 10 ms, too slowly at the end to fling.
  void drag_to(TouchPoint& at, float y) {
    const float step = (y - at.y) / 10.0F;
    for (int i = 0; i < 10; ++i) {
      at.y += step;
      now_ms += 10;
      move(at);
    }
    now_ms += 200;
  }
  // How far the controls are drawn below their place.
  [[nodiscard]] float offset() const {
    const ui::UiState& state = rig.controller.state();
    return ui::reveal_of(ui::panel_surface(ui::UiScreen::Controls), state.reveals,
                         rig.controller.layout().draw_list)
        .offset;
  }
  // From their upper edge to the bottom of the screen.
  [[nodiscard]] float height() const {
    const ui::LayoutResult layout = rig.controller.layout();
    return static_cast<float>(layout.viewport.height) - layout.drawer_rect.y;
  }
};

} // namespace

TEST_CASE("a drag down on the controls follows the finger and closes them", "[android][controls]") {
  for (const ui::Viewport& viewport :
       {ui::mobile_viewport(), ui::landscape_phone_viewport(), ui::foldable_viewport(),
        ui::tablet_viewport(), ui::landscape_tablet_viewport()}) {
    // On a button, on the name, and on the panel beside them.
    for (const char* const id : {"next", "preset_title", "transport_dock"}) {
      INFO(viewport.name << " from=" << id);
      ControlsFingers f(viewport);
      const ui::Rect dock = f.controller.layout().drawer_rect;
      REQUIRE(dock.h > 0.0F);
      const TouchPoint from = std::string_view(id) == "transport_dock"
                                  ? TouchPoint{dock.x + 6.0F, dock.y + 6.0F}
                                  : widget_center(f.controller, id);
      const float height = f.height();

      TouchPoint at = from;
      f.down(at);
      f.drag_to(at, from.y + kControlsSlop + height * 0.3F);
      CHECK(f.offset() == Catch::Approx(height * 0.3F).margin(1.0F));
      f.up(at); // Short of a third: back up, and nothing was pressed.
      f.controller.tick(0.3);
      CHECK(f.offset() == 0.0F);
      CHECK(f.screen() == ui::UiScreen::Controls);
      CHECK(f.rig.current_id() == f.playing);

      at = from;
      f.down(at);
      f.drag_to(at, from.y + kControlsSlop + height * 0.4F);
      f.up(at);
      CHECK(f.screen() == ui::UiScreen::None);
      f.controller.tick(0.05); // They slide on down, as a drawer does.
      CHECK(f.controller.state().has_leaving());
      CHECK(f.offset() > height * 0.4F);
      f.controller.tick(0.3);
      CHECK_FALSE(f.controller.state().has_leaving());
      CHECK(f.rig.current_id() == f.playing);
    }
  }
}

TEST_CASE("a fling down closes the controls", "[android][controls]") {
  ControlsFingers f;
  TouchPoint at = widget_center(f.controller, "next");
  f.down(at);
  for (int i = 0; i < 10; ++i) { // 1500 px/s, 500 dp/s.
    f.now_ms += 10;
    at.y += 15.0F;
    f.move(at);
  }
  f.up(at);
  CHECK(f.screen() == ui::UiScreen::None);
  CHECK(f.rig.current_id() == f.playing);
}

TEST_CASE("a tap on a button of the controls still presses it when it slips down",
          "[android][controls]") {
  ControlsFingers f;
  TouchPoint at = widget_center(f.controller, "next");
  f.down(at);
  at.y += kControlsSlop - 12.0F;
  f.now_ms += 20;
  f.move(at);
  CHECK(f.offset() == 0.0F);
  f.up(at);
  CHECK(f.screen() == ui::UiScreen::Controls);
  CHECK(f.rig.current_id() != f.playing);
}

TEST_CASE("only a drag that sets out down on the controls moves them", "[android][controls]") {
  ControlsFingers f;
  const TouchPoint button = widget_center(f.controller, "next");
  for (const TouchPoint to :
       {TouchPoint{button.x, button.y - 400.0F}, TouchPoint{button.x - 400.0F, button.y + 60.0F}}) {
    f.stroke(button, to);
    CHECK(f.screen() == ui::UiScreen::Controls);
    CHECK(f.offset() == 0.0F);
  }
  // On the visual above them a stroke down is nothing.
  f.stroke(kVisual, {kVisual.x, kVisual.y + 600.0F});
  CHECK(f.screen() == ui::UiScreen::Controls);
  CHECK(f.offset() == 0.0F);
  CHECK(f.rig.current_id() == f.playing);
}

TEST_CASE("the controls do not hide under a finger that holds them", "[android][controls]") {
  ControlsFingers f;
  TouchPoint at = widget_center(f.controller, "next");
  f.down(at);
  f.drag_to(at, at.y + kControlsSlop + 100.0F);
  f.controller.tick(6.0);
  CHECK(f.screen() == ui::UiScreen::Controls);
  CHECK(f.offset() == 100.0F);
  f.up(at);
  f.controller.tick(0.3);
  CHECK(f.offset() == 0.0F);
  // Settled, they hide as before: a short slide with a fade.
  f.controller.tick(5.1);
  CHECK(f.screen() == ui::UiScreen::None);
  CHECK(f.controller.layout().draw_list.drawers[ui::panel_surface(ui::UiScreen::Controls)] == 0.0F);
}

TEST_CASE("a pull of the controls that is cut short leaves them open", "[android][controls]") {
  ControlsFingers f;
  TouchPoint at = widget_center(f.controller, "next");
  f.down(at);
  f.drag_to(at, at.y + kControlsSlop + 200.0F);
  REQUIRE(f.offset() == 200.0F);
  SECTION("by a second finger") {
    f.down(kVisual, false, 2);
    f.up(at);
    f.up(kVisual, 2);
  }
  SECTION("by Android, or because the app leaves the screen") {
    touch_cancel(f.controller, f.tracker);
  }
  f.controller.tick(0.3);
  CHECK(f.offset() == 0.0F);
  CHECK(f.screen() == ui::UiScreen::Controls);
}

TEST_CASE("with reduced motion the controls follow the finger and go at once",
          "[android][controls]") {
  ui::Viewport viewport = ui::mobile_viewport();
  viewport.reduced_motion = true;
  ControlsFingers f(viewport);
  const TouchPoint from = widget_center(f.controller, "next");
  TouchPoint at = from;
  f.down(at);
  f.drag_to(at, from.y + kControlsSlop + 100.0F);
  CHECK(f.offset() == 100.0F);
  f.up(at);
  CHECK(f.offset() == 0.0F);

  at = from;
  f.down(at);
  f.drag_to(at, from.y + kControlsSlop + f.height() * 0.4F);
  f.up(at);
  CHECK(f.screen() == ui::UiScreen::None);
  CHECK_FALSE(f.controller.state().has_leaving());
}

TEST_CASE("the controls are not pulled by a mouse or on a television", "[android][controls]") {
  for (const auto& [viewport, mode] : {std::pair{ui::desktop_viewport(), ui::InputMode::Pointer},
                                       std::pair{ui::mobile_viewport(), ui::InputMode::Pointer},
                                       std::pair{ui::tv_viewport(), ui::InputMode::DPad}}) {
    INFO(viewport.name);
    ControlsFingers f(viewport);
    f.controller.set_input_mode(mode);
    f.controller.tick(0.3);
    const TouchPoint button = widget_center(f.controller, "next");
    CHECK_FALSE(f.controller.can_pull_drawer(button.x, button.y));
  }
}

TEST_CASE("the library stays a side panel for a mouse, which has no drag", "[android][drawer]") {
  DrawerFingers f(ui::desktop_viewport());
  f.controller.set_input_mode(ui::InputMode::Pointer);
  const ui::LibraryScrollInfo scroll = f.controller.layout().library_scroll;
  CHECK_FALSE(
      f.controller.can_pull_drawer(scroll.grid_rect.x + 20.0F, scroll.panel_rect.y + 20.0F));
}

TEST_CASE("gaps between the buttons belong to the panel, the visual around it keeps its gestures",
          "[android]") {
  for (const ui::Viewport& viewport :
       {ui::mobile_viewport(), ui::narrow_phone_viewport(), ui::large_text_phone_viewport(),
        ui::landscape_phone_viewport(), ui::foldable_viewport()}) {
    INFO(viewport.name);
    Fingers f;
    Controller& controller = f.rig.controller;
    controller.set_viewport(viewport);
    controller.dispatch(ui::UiAction::ShowOverlay);
    controller.tick(1.0);
    const ui::LayoutResult layout =
        ui::compute_layout(controller.state(), viewport, ui::InputMode::Touch);
    const auto inside = [](const ui::Rect& r, TouchPoint p) {
      return p.x >= r.x && p.y >= r.y && p.x < r.x + r.w && p.y < r.y + r.h;
    };
    const auto dock = std::find_if(layout.widgets.begin(), layout.widgets.end(),
                                   [](const ui::WidgetBox& w) { return w.id == "transport_dock"; });
    REQUIRE(dock != layout.widgets.end());

    // Every point of the panel that is on no button, the passive name and author included.
    std::vector<TouchPoint> gaps;
    int on_visual = 0;
    const float step = 4.0F * viewport.density_scale;
    for (float y = dock->rect.y + 1.0F; y < dock->rect.y + dock->rect.h; y += step) {
      for (float x = dock->rect.x + 1.0F; x < dock->rect.x + dock->rect.w; x += step) {
        const TouchPoint at{x, y};
        on_visual += touch_target(controller, at) == TouchTarget::Panel ? 0 : 1;
        if (std::none_of(layout.widgets.begin(), layout.widgets.end(), [&](const ui::WidgetBox& w) {
              return w.focusable && inside(w.rect, at);
            })) {
          gaps.push_back(at);
        }
      }
    }
    CHECK(on_visual == 0);
    REQUIRE(gaps.size() > 50U);

    const std::string playing = f.rig.current_id();
    for (std::size_t i = 0; i < gaps.size(); i += gaps.size() / 16U) {
      f.tap(gaps[i]);
      f.tap(gaps[i]);
      f.stroke(gaps[i], {gaps[i].x, gaps[i].y - 400.0F});
      f.stroke(gaps[i], {gaps[i].x - 400.0F, gaps[i].y});
      f.wait(300);
    }
    CHECK(f.screen() == ui::UiScreen::Controls);
    CHECK_FALSE(f.liked());
    CHECK(f.rig.current_id() == playing);

    // Just above the panel: double tap, swipe up, and a single tap.
    const TouchPoint above{dock->rect.x + dock->rect.w * 0.5F, dock->rect.y - 2.0F};
    REQUIRE(touch_target(controller, above) == TouchTarget::Visual);
    f.tap(above);
    f.tap(above);
    f.wait(300);
    CHECK(f.liked());
    CHECK(f.screen() == ui::UiScreen::Controls);
    controller.tick(3.0); // The message over the panel goes away.
    f.stroke(above, {above.x, above.y - 400.0F});
    CHECK(f.screen() == ui::UiScreen::Library);
    controller.dispatch(ui::UiAction::CloseScreen);
    f.tap(above);
    f.wait(300);
    CHECK(f.screen() == ui::UiScreen::None);

    // The panel is still fading out, but the visual under it already takes the gestures.
    REQUIRE(controller.state().has_leaving());
    CHECK(touch_target(controller, gaps.front()) == TouchTarget::Visual);
    f.stroke(gaps.front(), {gaps.front().x, gaps.front().y - 400.0F});
    CHECK(f.screen() == ui::UiScreen::Library);
  }
}

TEST_CASE("swipe up opens the library without showing the controls", "[android]") {
  Fingers f;
  f.stroke(kVisual, {kVisual.x, kVisual.y - 400.0F});
  CHECK(f.screen() == ui::UiScreen::Library);
}

TEST_CASE("a tap followed by a swipe does both in order", "[android]") {
  Fingers f;
  const std::string first = f.rig.current_id();
  f.tap(kVisual);
  f.stroke(kVisual, {kVisual.x - 400.0F, kVisual.y});
  CHECK(f.screen() == ui::UiScreen::Controls); // The tap.
  CHECK(f.rig.current_id() != first);          // The swipe.
  CHECK_FALSE(f.liked());
  f.wait(1000);
  CHECK(f.screen() == ui::UiScreen::Controls);
}

TEST_CASE("swipes from panels and system edges are ignored", "[android]") {
  Fingers f;
  const std::string first = f.rig.current_id();

  // Android's Home and Back gestures start at an edge.
  f.stroke({540.0F, 2390.0F}, {540.0F, 1800.0F}, true);
  f.stroke({10.0F, 1200.0F}, {600.0F, 1200.0F}, true);
  CHECK(f.screen() == ui::UiScreen::None);
  CHECK(f.rig.current_id() == first);

  // A drag that starts on the controls is not a swipe on the visual.
  f.rig.controller.dispatch(ui::UiAction::ShowOverlay);
  const TouchPoint button = widget_center(f.rig.controller, "next");
  f.stroke(button, {button.x, button.y - 500.0F});
  f.stroke(button, {button.x - 500.0F, button.y});
  CHECK(f.screen() == ui::UiScreen::Controls);
  CHECK(f.rig.current_id() == first);

  // Nor is one inside the library or Settings.
  f.rig.controller.dispatch(ui::UiAction::OpenScreen, {.screen = ui::UiScreen::Library});
  f.stroke(kVisual, {kVisual.x - 400.0F, kVisual.y});
  CHECK(f.rig.current_id() == first);
  f.rig.controller.dispatch(ui::UiAction::OpenScreen, {.screen = ui::UiScreen::Settings});
  f.stroke({540.0F, 700.0F}, {140.0F, 700.0F});
  CHECK(f.rig.current_id() == first);
}

TEST_CASE("cancelled strokes do nothing", "[android]") {
  Fingers f;
  SECTION("a second finger cancels a swipe") {
    f.down(kVisual);
    f.down({800.0F, 1200.0F}, false, 2);
    f.up({540.0F, 600.0F});
    f.up({800.0F, 600.0F}, 2);
    CHECK(f.screen() == ui::UiScreen::None);
  }
  SECTION("a second finger on the second tap leaves the first a single tap") {
    f.tap(kVisual);
    f.down(kVisual);
    f.down({800.0F, 1200.0F}, false, 2);
    f.up(kVisual);
    f.up({800.0F, 1200.0F}, 2);
    CHECK(f.screen() == ui::UiScreen::Controls);
    CHECK_FALSE(f.liked());
  }
  SECTION("a second press held too long is not a double tap") {
    f.tap(kVisual);
    f.down(kVisual);
    f.wait(2000);
    f.up(kVisual);
    CHECK(f.screen() == ui::UiScreen::Controls);
    CHECK_FALSE(f.liked());
  }
  SECTION("cancel() forgets a waiting tap") {
    f.tap(kVisual);
    f.tracker.cancel();
    f.wait(1000);
    CHECK(f.screen() == ui::UiScreen::None);
  }
}

TEST_CASE("a tap keeps the controls from hiding while it waits", "[android]") {
  Fingers f;
  f.rig.controller.dispatch(ui::UiAction::ShowOverlay);
  f.rig.controller.tick(4.9);
  f.tap(kVisual);
  f.rig.controller.tick(0.2);
  CHECK(f.screen() == ui::UiScreen::Controls);
  f.wait(261);
  CHECK(f.screen() == ui::UiScreen::None);
}

TEST_CASE("the system gesture area is the insets, at least 24 dp", "[android]") {
  const auto area = [](TouchPoint at, const EdgeInsets& insets) {
    return in_system_gesture_area(at, 1080, 2400, insets, kDensity);
  };
  const EdgeInsets insets{.left = 90.0F, .top = 100.0F, .right = 90.0F, .bottom = 96.0F};
  CHECK_FALSE(area({540.0F, 1200.0F}, insets));
  CHECK(area({89.0F, 1200.0F}, insets));
  CHECK_FALSE(area({91.0F, 1200.0F}, insets));
  CHECK(area({991.0F, 1200.0F}, insets));
  CHECK_FALSE(area({989.0F, 1200.0F}, insets));
  CHECK(area({540.0F, 99.0F}, insets));
  CHECK(area({540.0F, 2305.0F}, insets));
  CHECK_FALSE(area({540.0F, 2303.0F}, insets));
  // Nothing reported: 24 dp (72 px) from every edge all the same.
  CHECK(area({540.0F, 2329.0F}, {}));
  CHECK_FALSE(area({540.0F, 2327.0F}, {}));
}

TEST_CASE("vertical drag scrolls Settings and horizontal drag adjusts bass slider", "[android]") {
  Fingers f;
  f.rig.controller.set_viewport(ui::landscape_phone_viewport());
  f.rig.controller.set_input_mode(ui::InputMode::Touch);
  f.rig.controller.dispatch(ui::UiAction::OpenScreen, {.screen = ui::UiScreen::Settings});
  REQUIRE(f.screen() == ui::UiScreen::Settings);

  const std::string first = f.rig.current_id();
  // Drag vertically on empty area of Settings panel to scroll.
  const ui::LayoutResult layout = ui::compute_layout(
      f.rig.controller.state(), f.rig.controller.viewport(), ui::InputMode::Touch);
  const ui::Rect content = layout.settings_scroll.content_rect;
  const TouchPoint start{content.x + content.w * 0.5F, content.y + content.h * 0.7F};
  touch_down(f.rig.controller, f.tracker, 1, start, f.now_ms * kMs, kDensity, false);
  const ScrollDelta scroll =
      f.tracker.motion(1, {start.x, start.y - 300.0F}, (f.now_ms + 50) * kMs, kDensity);
  CHECK(scroll.dy > 0.0F);
  f.rig.controller.scroll_settings(scroll.dy);
  CHECK(f.rig.controller.state().settings_scroll_offset > 0.0F);
  f.tracker.up(1, {start.x, start.y - 300.0F}, (f.now_ms + 100) * kMs, kDensity);
  CHECK(f.rig.current_id() == first);

  // Scroll back to top and drag horizontally across the bass slider.
  f.rig.controller.scroll_settings(-10000.0F);
  const ui::LayoutResult top = ui::compute_layout(
      f.rig.controller.state(), f.rig.controller.viewport(), ui::InputMode::Touch);
  const ui::Rect slider = top.settings_scroll.bass_slider_rect;
  const TouchPoint s_start{slider.x + slider.w * 0.5F, slider.y + slider.h * 0.5F};
  const TouchPoint s_end{slider.x + slider.w * 0.9F, slider.y + slider.h * 0.5F};
  touch_down(f.rig.controller, f.tracker, 2, s_start, (f.now_ms + 200) * kMs, kDensity, false);
  const ScrollDelta drag = f.tracker.motion(2, s_end, (f.now_ms + 250) * kMs, kDensity);
  REQUIRE(drag.slider_x.has_value());
  f.rig.controller.set_bass_slider_at(*drag.slider_x);
  CHECK(f.rig.controller.settings().bass_reaction_percent >= 170);
  const auto up = f.tracker.up(2, s_end, (f.now_ms + 300) * kMs, kDensity);
  CHECK(up == Gesture::None);
  CHECK_FALSE(f.tracker.has_momentum());
  CHECK(f.rig.current_id() == first);
}

TEST_CASE("a drag scrolls Listening to and its momentum goes on", "[android]") {
  Fingers f;
  // While all rows fit, they are plain buttons: a tap that slips a little still counts.
  f.rig.controller.set_viewport(ui::mobile_viewport());
  f.rig.controller.set_input_mode(ui::InputMode::Touch);
  f.rig.controller.dispatch(ui::UiAction::OpenScreen, {.screen = ui::UiScreen::SoundSource});
  const ui::Rect fits = f.rig.controller.layout().settings_scroll.content_rect;
  CHECK(touch_target(f.rig.controller, {fits.x + fits.w * 0.5F, fits.y + fits.h * 0.5F}) ==
        TouchTarget::Panel);
  f.rig.controller.dispatch(ui::UiAction::CloseScreen);

  // Short enough that the three rows do not fit.
  ui::Viewport viewport = ui::landscape_phone_viewport();
  viewport.height = 600;
  f.rig.controller.set_viewport(viewport);
  f.rig.controller.set_input_mode(ui::InputMode::Touch);
  f.rig.controller.set_microphone_supported(true);
  f.rig.controller.dispatch(ui::UiAction::OpenScreen, {.screen = ui::UiScreen::SoundSource});
  const ui::SettingsScrollInfo list = f.rig.controller.layout().settings_scroll;
  REQUIRE(list.max_scroll > 60.0F);

  const TouchPoint start{list.content_rect.x + list.content_rect.w * 0.5F,
                         list.content_rect.y + list.content_rect.h * 0.8F};
  REQUIRE(touch_target(f.rig.controller, start) == TouchTarget::Settings);
  touch_down(f.rig.controller, f.tracker, 1, start, f.now_ms * kMs, kDensity, false);
  const TouchPoint end{start.x, start.y - 40.0F};
  const ScrollDelta delta = f.tracker.motion(1, end, (f.now_ms + 20) * kMs, kDensity);
  CHECK(delta.dy == 40.0F);
  CHECK(f.rig.controller.scroll_settings(delta.dy));
  touch_up(f.rig.controller, f.tracker, 1, end, (f.now_ms + 21) * kMs, kDensity);
  CHECK_FALSE(f.rig.controller.state().demo_mode); // No row was pressed.
  touch_tick(f.rig.controller, f.tracker, (f.now_ms + 60) * kMs, kDensity);
  CHECK(f.rig.controller.state().sound_source_scroll_offset > 40.0F);
}

TEST_CASE("slanted drag on bass slider switches to scrolling Settings", "[android]") {
  Fingers f;
  f.rig.controller.set_viewport(ui::landscape_phone_viewport());
  f.rig.controller.set_input_mode(ui::InputMode::Touch);
  f.rig.controller.dispatch(ui::UiAction::OpenScreen, {.screen = ui::UiScreen::Settings});
  REQUIRE(f.screen() == ui::UiScreen::Settings);

  const int initial_bass = f.rig.controller.settings().bass_reaction_percent;
  const ui::LayoutResult top = ui::compute_layout(
      f.rig.controller.state(), f.rig.controller.viewport(), ui::InputMode::Touch);
  const ui::Rect slider = top.settings_scroll.bass_slider_rect;
  const TouchPoint start{slider.x + slider.w * 0.5F, slider.y + slider.h * 0.5F};
  REQUIRE(touch_target(f.rig.controller, start) == TouchTarget::SettingsSlider);

  // Move vertically more than 1.5x horizontal past slop (10 dp * 3.0 = 30 px).
  const TouchPoint mid{start.x + 20.0F, start.y - 60.0F};
  const TouchPoint end{start.x + 25.0F, start.y - 120.0F};
  touch_down(f.rig.controller, f.tracker, 1, start, f.now_ms * kMs, kDensity, false);
  const ScrollDelta first_step = f.tracker.motion(1, mid, (f.now_ms + 32) * kMs, kDensity);
  CHECK_FALSE(first_step.slider_x.has_value());
  CHECK(first_step.dy == 60.0F);
  f.rig.controller.scroll_settings(first_step.dy);
  CHECK(f.rig.controller.state().settings_scroll_offset == 60.0F);

  // Continued motion keeps scrolling Settings rather than dragging the slider.
  const ScrollDelta second_step = f.tracker.motion(1, end, (f.now_ms + 64) * kMs, kDensity);
  CHECK_FALSE(second_step.slider_x.has_value());
  CHECK(second_step.dy == 60.0F);
  f.rig.controller.scroll_settings(second_step.dy);
  CHECK(f.rig.controller.state().settings_scroll_offset == 120.0F);
  CHECK(f.rig.controller.settings().bass_reaction_percent == initial_bass);

  const auto up = f.tracker.up(1, end, (f.now_ms + 80) * kMs, kDensity);
  CHECK(up == Gesture::None);
}
