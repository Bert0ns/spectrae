#include "app/session.hpp"
#include "hosts/android/touch_input.hpp"
#include "hosts/desktop/desktop_controller.hpp"
#include "hosts/desktop/host_support.hpp"
#include "ports/i_clock.hpp"
#include "ui/layout.hpp"

#include "contract/null_visualizer_engine.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

using namespace spectrae;
using hosts::android::apply_gesture;
using hosts::android::classify_stroke;
using hosts::android::EdgeInsets;
using hosts::android::Gesture;
using hosts::android::in_system_gesture_area;
using hosts::android::layout_insets;
using hosts::android::ScrollDelta;
using hosts::android::touch_down;
using hosts::android::touch_target;
using hosts::android::touch_tick;
using hosts::android::touch_up;
using hosts::android::TouchPoint;
using hosts::android::TouchTarget;
using hosts::android::TouchTracker;
using hosts::desktop::DesktopController;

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
  hosts::desktop::BuiltinPresetRepository repository{test_presets()};
  app::Session session{clock, nullptr, &engine, &repository};
  DesktopController controller;

  Rig() {
    session.start();
    session.tick({0, 1080, 2400});
    controller.set_viewport(ui::mobile_viewport());
    controller.set_input_mode(ui::InputMode::Touch);
    controller.bind_director(&session.director());
  }

  [[nodiscard]] std::string current_id() const {
    const core::PresetMetadata* preset = session.director().current_preset();
    return preset == nullptr ? std::string() : preset->id;
  }
};

TouchPoint widget_center(const DesktopController& controller, std::string_view id) {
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
  hosts::desktop::HostRequest up(TouchPoint at, std::uint64_t finger = 1) {
    return touch_up(rig.controller, tracker, finger, at, now_ms * kMs, kDensity);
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
  hosts::desktop::BuiltinPresetRepository repository(many);
  app::Session session(clock, nullptr, &engine, &repository);
  session.start();
  session.tick({0, 1080, 2400});

  DesktopController controller;
  controller.set_viewport(ui::mobile_viewport());
  controller.set_input_mode(ui::InputMode::Touch);
  controller.bind_director(&session.director());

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

  // A panel beside the visual closes at once on a tap next to it.
  f.rig.controller.set_viewport({"tablet", 2400, 1600, 2.0F, false});
  f.rig.controller.dispatch(ui::UiAction::OpenScreen, {.screen = ui::UiScreen::Library});
  const TouchPoint beside{100.0F, 700.0F};
  REQUIRE(touch_target(f.rig.controller, beside) == TouchTarget::BesideSheet);
  f.tap(beside);
  CHECK(f.screen() == ui::UiScreen::Controls);
}

TEST_CASE("a tap above the library's drawer closes it at once", "[android][library]") {
  Fingers f;
  DesktopController& controller = f.rig.controller;
  controller.dispatch(ui::UiAction::OpenScreen, {.screen = ui::UiScreen::Library});
  const TouchPoint above{540.0F, 300.0F};
  const TouchPoint handle = widget_center(controller, "library_handle");
  CHECK(touch_target(controller, above) == TouchTarget::BesideSheet);
  CHECK(touch_target(controller, handle) == TouchTarget::Library);
  CHECK(touch_target(controller, {540.0F, 1500.0F}) == TouchTarget::Library);
  f.tap(handle);
  CHECK(f.screen() == ui::UiScreen::Library);
  f.tap(above);
  CHECK(f.screen() == ui::UiScreen::Controls);
}

TEST_CASE("gaps between the buttons belong to the panel, the visual around it keeps its gestures",
          "[android]") {
  for (const ui::Viewport& viewport :
       {ui::mobile_viewport(), ui::narrow_phone_viewport(), ui::large_text_phone_viewport(),
        ui::landscape_phone_viewport(), ui::foldable_viewport()}) {
    INFO(viewport.name);
    Fingers f;
    DesktopController& controller = f.rig.controller;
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

  // Nor is one inside the library, or on a screen that covers the visual.
  f.rig.controller.dispatch(ui::UiAction::OpenScreen, {.screen = ui::UiScreen::Library});
  f.stroke(kVisual, {kVisual.x - 400.0F, kVisual.y});
  CHECK(f.rig.current_id() == first);
  f.rig.controller.dispatch(ui::UiAction::OpenScreen, {.screen = ui::UiScreen::Settings});
  f.stroke({540.0F, 100.0F}, {140.0F, 100.0F});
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
