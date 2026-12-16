#include "app/session.hpp"
#include "hosts/android/touch_input.hpp"
#include "hosts/desktop/desktop_controller.hpp"
#include "hosts/desktop/host_support.hpp"
#include "ports/i_clock.hpp"
#include "ui/layout.hpp"

#include "contract/null_visualizer_engine.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

using namespace spectrae;
using hosts::android::apply_gesture;
using hosts::android::classify_stroke;
using hosts::android::Gesture;
using hosts::android::TouchPoint;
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
  tracker.down(7, {100.0F, 100.0F}, 0);
  CHECK(tracker.up(7, {100.0F, 100.0F}, 100 * kMs, kDensity) == Gesture::Tap);

  tracker.down(7, {900.0F, 100.0F}, 0);
  CHECK(tracker.up(7, {300.0F, 120.0F}, 250 * kMs, kDensity) == Gesture::SwipeLeft);

  // A pinch: the second finger cancels the first finger's stroke.
  tracker.down(1, {100.0F, 100.0F}, 0);
  tracker.down(2, {200.0F, 200.0F}, 10 * kMs);
  CHECK_FALSE(tracker.up(2, {200.0F, 200.0F}, 50 * kMs, kDensity).has_value());
  CHECK(tracker.up(1, {100.0F, 100.0F}, 60 * kMs, kDensity) == Gesture::None);

  // An up for an untracked finger is ignored, and cancel() forgets the stroke.
  CHECK_FALSE(tracker.up(9, {0.0F, 0.0F}, 0, kDensity).has_value());
  tracker.down(3, {0.0F, 0.0F}, 0);
  tracker.cancel();
  CHECK_FALSE(tracker.up(3, {0.0F, 0.0F}, kMs, kDensity).has_value());
  tracker.down(4, {0.0F, 0.0F}, 0);
  CHECK(tracker.up(4, {0.0F, 0.0F}, kMs, kDensity) == Gesture::Tap);
}

TEST_CASE("taps reveal, trigger, and hide the touch overlay", "[android]") {
  Rig rig;
  const ui::UiState& state = rig.controller.state();
  REQUIRE_FALSE(state.overlay_visible);

  // A tap anywhere on the pure visualization only reveals the overlay.
  const std::string first = rig.current_id();
  apply_gesture(rig.controller, Gesture::Tap, {540.0F, 1200.0F});
  CHECK(state.overlay_visible);
  CHECK(rig.current_id() == first);

  // A tap on Next switches the preset and keeps the overlay up.
  apply_gesture(rig.controller, Gesture::Tap, widget_center(rig.controller, "next"));
  CHECK(rig.current_id() != first);
  CHECK(state.overlay_visible);

  apply_gesture(rig.controller, Gesture::Tap, widget_center(rig.controller, "prev"));
  CHECK(rig.current_id() == first);

  apply_gesture(rig.controller, Gesture::Tap, widget_center(rig.controller, "play_pause_lock"));
  CHECK(state.is_locked);

  // It still auto-hides after 3 s.
  rig.controller.tick(3.1);
  CHECK_FALSE(state.overlay_visible);

  // A tap on the visualization while the overlay is up hides it at once.
  apply_gesture(rig.controller, Gesture::Tap, {540.0F, 1200.0F});
  REQUIRE(state.overlay_visible);
  apply_gesture(rig.controller, Gesture::Tap, {540.0F, 1200.0F});
  CHECK_FALSE(state.overlay_visible);
}

TEST_CASE("swipes change presets without revealing the overlay", "[android]") {
  Rig rig;
  const std::string first = rig.current_id();
  apply_gesture(rig.controller, Gesture::SwipeLeft, {});
  const std::string second = rig.current_id();
  CHECK(second != first);
  CHECK_FALSE(rig.controller.state().overlay_visible);
  apply_gesture(rig.controller, Gesture::SwipeRight, {});
  CHECK(rig.current_id() == first);
  apply_gesture(rig.controller, Gesture::None, {});
  CHECK(rig.current_id() == first);
}

TEST_CASE("tapping the engine button requests an engine toggle and keeps overlay up", "[android]") {
  Rig rig;
  rig.controller.set_engine_label("MILKDROP");
  apply_gesture(rig.controller, Gesture::Tap, {540.0F, 1200.0F});
  REQUIRE(rig.controller.state().overlay_visible);

  const hosts::desktop::HostRequest req =
      apply_gesture(rig.controller, Gesture::Tap, widget_center(rig.controller, "engine_toggle"));
  CHECK(req == hosts::desktop::HostRequest::ToggleEngine);
  CHECK(rig.controller.state().overlay_visible);
}

TEST_CASE("tapping pin_overlay pins the touch overlay and protects against accidental canvas hide",
          "[android]") {
  Rig rig;
  apply_gesture(rig.controller, Gesture::Tap, {540.0F, 1200.0F});
  REQUIRE(rig.controller.state().overlay_visible);
  REQUIRE_FALSE(rig.controller.state().overlay_pinned);

  apply_gesture(rig.controller, Gesture::Tap, widget_center(rig.controller, "pin_overlay"));
  CHECK(rig.controller.state().overlay_pinned);
  CHECK(rig.controller.state().overlay_visible);

  // Stays visible past 3s and ignores empty canvas taps while pinned.
  rig.controller.tick(10.0);
  CHECK(rig.controller.state().overlay_visible);
  apply_gesture(rig.controller, Gesture::Tap, {540.0F, 1200.0F});
  CHECK(rig.controller.state().overlay_visible);
  CHECK(rig.controller.state().overlay_pinned);

  // Tapping pin_overlay again unpins and lets auto-hide resume.
  apply_gesture(rig.controller, Gesture::Tap, widget_center(rig.controller, "pin_overlay"));
  CHECK_FALSE(rig.controller.state().overlay_pinned);
  CHECK(rig.controller.state().overlay_visible);
  rig.controller.tick(3.1);
  CHECK_FALSE(rig.controller.state().overlay_visible);
}

TEST_CASE("TouchTracker disambiguates vertical drawer drag-scroll from preset tap-to-select",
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

  // Open overlay and preset drawer.
  apply_gesture(controller, Gesture::Tap, {540.0F, 1200.0F});
  apply_gesture(controller, Gesture::Tap, widget_center(controller, "presets_drawer"));
  REQUIRE(controller.state().preset_drawer_open);
  REQUIRE(controller.state().drawer_presets.size() == 32);

  const std::string initial_preset = controller.state().preset_name;
  const TouchPoint start = widget_center(controller, "drawer_item_2");
  REQUIRE(controller.is_point_in_drawer(start.x, start.y));

  // 1. Vertical drag inside the drawer past threshold (10dp * 3.0 = 30px) enters drag-scroll,
  // emits continuous scroll deltas, and suppresses tap-to-select on finger up.
  TouchTracker tracker;
  tracker.down(1, start, 0, controller.is_point_in_drawer(start.x, start.y));
  // Small initial jitter (12px < 30px) does not start scrolling yet.
  CHECK(tracker.motion(1, {start.x, start.y - 12.0F}, kDensity) == 0.0F);
  CHECK_FALSE(tracker.is_dragging_drawer());

  // Dragging upward by 400px scrolls down the preset list.
  const float delta1 = tracker.motion(1, {start.x, start.y - 400.0F}, kDensity);
  CHECK(delta1 == 400.0F);
  CHECK(tracker.is_dragging_drawer());
  controller.scroll_drawer(delta1);
  CHECK(controller.state().drawer_scroll_offset == 400.0F);

  // Continuing drag by another 600px accumulates scroll offset smoothly.
  const float delta2 = tracker.motion(1, {start.x, start.y - 1000.0F}, kDensity);
  CHECK(delta2 == 600.0F);
  controller.scroll_drawer(delta2);
  CHECK(controller.state().drawer_scroll_offset == 1000.0F);

  // Even if finger drags back near start before lifting, tap-to-select stays suppressed.
  const std::optional<Gesture> drag_up =
      tracker.up(1, {start.x, start.y - 1000.0F}, 250 * kMs, kDensity);
  REQUIRE(drag_up.has_value());
  CHECK(*drag_up == Gesture::None);
  CHECK_FALSE(tracker.is_dragging_drawer());
  apply_gesture(controller, *drag_up, {start.x, start.y - 1000.0F});
  CHECK(controller.state().preset_name == initial_preset);

  // 2. A short tap (below drag threshold) inside the scrolled drawer selects the exact scrolled
  // row cleanly.
  // Pick a visible scrolled row well past index 0 (e.g. drawer_item_8).
  const TouchPoint tap_target = widget_center(controller, "drawer_item_8");
  const std::string expected_name = controller.state().drawer_presets[8];
  tracker.down(2, tap_target, 0, controller.is_point_in_drawer(tap_target.x, tap_target.y));
  CHECK(tracker.motion(2, {tap_target.x + 4.0F, tap_target.y + 10.0F}, kDensity) == 0.0F);
  CHECK_FALSE(tracker.is_dragging_drawer());
  const std::optional<Gesture> tap_up =
      tracker.up(2, {tap_target.x + 4.0F, tap_target.y + 10.0F}, 120 * kMs, kDensity);
  REQUIRE(tap_up.has_value());
  CHECK(*tap_up == Gesture::Tap);
  apply_gesture(controller, *tap_up, {tap_target.x + 4.0F, tap_target.y + 10.0F});
  CHECK(controller.state().preset_name == expected_name);

  // 3. Motion starting outside the drawer never emits scroll deltas.
  tracker.down(3, {540.0F, 100.0F}, 0, false);
  CHECK(tracker.motion(3, {540.0F, 500.0F}, kDensity) == 0.0F);
  CHECK_FALSE(tracker.is_dragging_drawer());
  CHECK(tracker.up(3, {540.0F, 500.0F}, 200 * kMs, kDensity) == Gesture::None);

  // 4. Second finger cancels an active drawer drag cleanly.
  tracker.down(4, start, 0, true);
  CHECK(tracker.motion(4, {start.x, start.y - 100.0F}, kDensity) == 100.0F);
  CHECK(tracker.is_dragging_drawer());
  tracker.down(5, {start.x + 50.0F, start.y}, 50 * kMs, true);
  CHECK_FALSE(tracker.is_dragging_drawer());
  CHECK(tracker.motion(4, {start.x, start.y - 200.0F}, kDensity) == 0.0F);
  CHECK_FALSE(tracker.up(5, {start.x + 50.0F, start.y}, 80 * kMs, kDensity).has_value());
  CHECK(tracker.up(4, {start.x, start.y - 200.0F}, 90 * kMs, kDensity) == Gesture::None);
}
