#include "app/session.hpp"
#include "hosts/desktop/desktop_cli.hpp"
#include "hosts/desktop/desktop_controller.hpp"
#include "hosts/desktop/host_support.hpp"
#include "hosts/desktop/overlay_layer.hpp"
#include "ports/i_clock.hpp"
#include "ui/layout.hpp"
#include "ui/software_raster.hpp"

#include "contract/null_visualizer_engine.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

using namespace spectrae;
using hosts::desktop::DesktopController;
using hosts::desktop::HostRequest;
using hosts::desktop::Key;
using hosts::desktop::KeyBinding;

namespace {

std::vector<core::PresetMetadata> test_presets() {
  return {
      {.id = "a", .name = "ALPHA", .path = "a.milk", .tier = core::PresetTier::TvSafe},
      {.id = "b", .name = "BRAVO", .path = "b.milk", .tier = core::PresetTier::DesktopOnly},
      {.id = "c", .name = "CHARLIE", .path = "c.milk", .tier = core::PresetTier::TvSafe},
  };
}

// A running session with its first preset loaded, bound to a controller.
struct Rig {
  ports::FixedClock clock;
  contract::NullVisualizerEngine engine;
  hosts::desktop::BuiltinPresetRepository repository{test_presets()};
  app::Session session{clock, nullptr, &engine, &repository};
  DesktopController controller;

  Rig() {
    session.start();
    session.tick({0, 640, 360});
    controller.bind_director(&session.director());
  }

  [[nodiscard]] std::string current_id() const {
    const core::PresetMetadata* preset = session.director().current_preset();
    return preset == nullptr ? std::string() : preset->id;
  }
};

ui::Rect widget_rect(const DesktopController& controller, std::string_view id) {
  const ui::LayoutResult layout =
      ui::compute_layout(controller.state(), controller.viewport(), ui::InputMode::Pointer);
  for (const ui::WidgetBox& widget : layout.widgets) {
    if (widget.id == id) {
      return widget.rect;
    }
  }
  FAIL("widget not found: " << id);
  return {};
}

hosts::desktop::CliParseResult parse(std::initializer_list<std::string_view> args) {
  const std::vector<std::string_view> list(args);
  return hosts::desktop::parse_cli(list);
}

} // namespace

TEST_CASE("desktop controller starts as the pure full-screen visualization", "[desktop]") {
  const DesktopController controller;
  CHECK(controller.state().fullscreen);
  CHECK_FALSE(controller.state().overlay_visible);
  CHECK_FALSE(controller.state().preset_drawer_open);

  const DesktopController windowed(false);
  CHECK_FALSE(windowed.state().fullscreen);
  CHECK_FALSE(windowed.state().overlay_visible);
}

TEST_CASE("desktop keys map to UiActions and host commands", "[desktop]") {
  using hosts::desktop::binding_for;
  using ui::UiAction;
  const auto ui_action = [](Key key) {
    const KeyBinding binding = binding_for(key);
    REQUIRE(binding.kind == KeyBinding::Kind::Ui);
    return binding.action;
  };
  CHECK(ui_action(Key::F) == UiAction::ToggleFullscreen);
  CHECK(ui_action(Key::F11) == UiAction::ToggleFullscreen);
  CHECK(ui_action(Key::H) == UiAction::ToggleOverlay);
  CHECK(ui_action(Key::Space) == UiAction::ShowOverlay);
  CHECK(ui_action(Key::Tab) == UiAction::ShowOverlay);
  CHECK(ui_action(Key::Right) == UiAction::NextPreset);
  CHECK(ui_action(Key::N) == UiAction::NextPreset);
  CHECK(ui_action(Key::Left) == UiAction::PrevPreset);
  CHECK(ui_action(Key::P) == UiAction::PrevPreset);
  CHECK(ui_action(Key::L) == UiAction::ToggleLock);
  CHECK(ui_action(Key::V) == UiAction::ToggleFavorite);
  CHECK(ui_action(Key::B) == UiAction::BanPreset);
  CHECK(ui_action(Key::D) == UiAction::TogglePresetDrawer);
  CHECK(ui_action(Key::I) == UiAction::ToggleOverlayPin);
  CHECK(binding_for(Key::E).kind == KeyBinding::Kind::ToggleEngine);
  CHECK(binding_for(Key::Escape).kind == KeyBinding::Kind::Escape);
  CHECK(binding_for(Key::Q).kind == KeyBinding::Kind::Quit);
}

TEST_CASE("overlay shows on input and auto-hides after 3 seconds", "[desktop]") {
  DesktopController controller;
  CHECK(controller.handle_key(Key::Space) == HostRequest::None);
  CHECK(controller.state().overlay_visible);
  controller.tick(2.9);
  CHECK(controller.state().overlay_visible);
  controller.tick(0.2);
  CHECK_FALSE(controller.state().overlay_visible);

  // H toggles, Tab only shows.
  controller.handle_key(Key::H);
  CHECK(controller.state().overlay_visible);
  controller.handle_key(Key::Tab);
  CHECK(controller.state().overlay_visible);
  controller.handle_key(Key::H);
  CHECK_FALSE(controller.state().overlay_visible);
}

TEST_CASE("an open preset drawer keeps the overlay up", "[desktop]") {
  DesktopController controller;
  controller.handle_key(Key::D);
  CHECK(controller.state().overlay_visible);
  CHECK(controller.state().preset_drawer_open);
  for (int i = 0; i < 20; ++i) {
    controller.tick(0.5);
  }
  CHECK(controller.state().overlay_visible);

  controller.handle_key(Key::D);
  CHECK_FALSE(controller.state().preset_drawer_open);
  controller.tick(3.1);
  CHECK_FALSE(controller.state().overlay_visible);
}

TEST_CASE("Esc closes the drawer, then hides the overlay, then quits", "[desktop]") {
  DesktopController controller;
  controller.handle_key(Key::D);
  REQUIRE(controller.state().preset_drawer_open);

  CHECK(controller.handle_key(Key::Escape) == HostRequest::None);
  CHECK_FALSE(controller.state().preset_drawer_open);
  CHECK(controller.state().overlay_visible);

  CHECK(controller.handle_key(Key::Escape) == HostRequest::None);
  CHECK_FALSE(controller.state().overlay_visible);

  CHECK(controller.handle_key(Key::Escape) == HostRequest::Quit);

  // Q quits whatever is on screen.
  controller.handle_key(Key::D);
  CHECK(controller.handle_key(Key::Q) == HostRequest::Quit);
}

TEST_CASE("fullscreen and engine keys ask the host to act", "[desktop]") {
  DesktopController controller;
  CHECK(controller.handle_key(Key::F) == HostRequest::ApplyFullscreen);
  CHECK_FALSE(controller.state().fullscreen);
  CHECK(controller.handle_key(Key::F11) == HostRequest::ApplyFullscreen);
  CHECK(controller.state().fullscreen);
  CHECK(controller.handle_key(Key::E) == HostRequest::ToggleEngine);
  CHECK_FALSE(controller.state().overlay_visible);
}

TEST_CASE("preset keys drive the director without revealing the overlay", "[desktop]") {
  Rig rig;
  const ui::UiState& state = rig.controller.state();
  REQUIRE_FALSE(rig.current_id().empty());
  const std::uint64_t hidden_rev = rig.controller.revision();

  const std::string first = rig.current_id();
  rig.controller.handle_key(Key::Right);
  CHECK(rig.current_id() != first);
  CHECK_FALSE(state.overlay_visible);

  rig.controller.handle_key(Key::Left);
  CHECK(rig.current_id() == first);

  rig.controller.handle_key(Key::L);
  CHECK(rig.session.director().is_locked());

  rig.controller.handle_key(Key::V);
  CHECK(rig.session.director().current_preset()->favorite);

  const std::string before_ban = rig.current_id();
  rig.controller.handle_key(Key::B);
  CHECK(rig.current_id() != before_ban);
  CHECK(rig.session.director().catalog().find(before_ban)->banned);

  // While hidden, preset changes never bump the overlay revision or rebuild the drawer.
  CHECK(rig.controller.revision() == hidden_rev);
  CHECK(state.drawer_presets.empty());

  // Revealing the overlay syncs the director's latest state at once.
  rig.controller.handle_key(Key::H);
  CHECK(state.overlay_visible);
  CHECK(state.preset_name == rig.session.director().current_preset()->name);
  CHECK(state.is_locked);
  CHECK(rig.controller.revision() > hidden_rev);
}

TEST_CASE("UiState lists the playable presets in stable catalog order", "[desktop]") {
  Rig rig;
  const ui::UiState& state = rig.controller.state();
  // Hidden by default: drawer is not scanned until opened.
  CHECK(state.drawer_presets.empty());

  rig.controller.handle_key(Key::D);
  REQUIRE(state.overlay_visible);
  REQUIRE(state.preset_drawer_open);
  REQUIRE(state.drawer_presets == std::vector<std::string>{"ALPHA", "BRAVO", "CHARLIE"});
  CHECK(std::find(state.drawer_presets.begin(), state.drawer_presets.end(), state.preset_name) !=
        state.drawer_presets.end());
  CHECK((state.preset_tier == "TV-SAFE" || state.preset_tier == "DESKTOP"));

  const app::Dimensions full = rig.session.director().internal_dimensions(640, 360);
  CHECK(full.width == 640);
  CHECK(full.height == 360);

  rig.controller.set_audio_label("AUDIO: SYNTHETIC");
  rig.controller.set_frame_stats(59.0F, 0.75F);
  CHECK(state.audio_source_label == "AUDIO: SYNTHETIC");
  CHECK(state.fps == 59.0F);
  CHECK(state.internal_scale == 0.75F);
}

TEST_CASE("sync fast-paths while hidden and refreshes drawer on catalog changes", "[desktop]") {
  Rig rig;
  DesktopController& controller = rig.controller;
  const ui::UiState& state = controller.state();

  // Hidden: ticks and frame stats never bump revision or scan the drawer.
  const std::uint64_t hidden_rev = controller.revision();
  controller.tick(1.0 / 60.0);
  controller.set_frame_stats(45.0F, 0.85F);
  CHECK(controller.revision() == hidden_rev);
  CHECK(state.drawer_presets.empty());

  // Overlay visible without drawer: header syncs, drawer still skipped.
  controller.handle_key(Key::H);
  CHECK(state.overlay_visible);
  CHECK_FALSE(state.preset_drawer_open);
  CHECK(state.drawer_presets.empty());
  CHECK(state.fps == 45.0F);
  CHECK(state.internal_scale == 0.85F);

  // Opening the drawer populates the full catalog in stable order.
  controller.handle_key(Key::D);
  const std::vector<std::string> expected_order{"ALPHA", "BRAVO", "CHARLIE"};
  REQUIRE(state.drawer_presets == expected_order);
  const std::string first_name = state.preset_name;
  const std::uint64_t open_rev = controller.revision();

  // Unchanged ticks while open do not bump revision.
  controller.tick(1.0 / 60.0);
  CHECK(controller.revision() == open_rev);

  // Switching presets while open updates preset_name and bumps revision without reordering rows.
  controller.handle_key(Key::Right);
  CHECK(state.preset_name != first_name);
  CHECK(state.drawer_presets == expected_order);
  CHECK(controller.revision() > open_rev);

  // Banning removes the banned preset from the drawer while keeping the remaining order intact.
  const std::string banned_name = state.preset_name;
  controller.handle_key(Key::B);
  REQUIRE(state.drawer_presets.size() == 2);
  CHECK(std::find(state.drawer_presets.begin(), state.drawer_presets.end(), banned_name) ==
        state.drawer_presets.end());
  CHECK(std::find(state.drawer_presets.begin(), state.drawer_presets.end(), state.preset_name) !=
        state.drawer_presets.end());

  // Hiding the overlay bumps revision once, then stays quiet on subsequent hidden ticks.
  const std::uint64_t before_hide = controller.revision();
  controller.handle_key(Key::H);
  CHECK_FALSE(state.overlay_visible);
  CHECK(controller.revision() == before_hide + 1U);
  controller.tick(1.0 / 60.0);
  controller.set_frame_stats(30.0F, 0.5F);
  CHECK(controller.revision() == before_hide + 1U);
}

TEST_CASE("pointer clicks reveal the overlay, press buttons, and hide on empty space",
          "[desktop]") {
  Rig rig;
  DesktopController& controller = rig.controller;
  controller.set_viewport(ui::desktop_viewport());

  CHECK(controller.handle_pointer_click(640.0F, 360.0F) == HostRequest::None);
  CHECK(controller.state().overlay_visible);
  const std::string first = rig.current_id();

  const ui::Rect next = widget_rect(controller, "next");
  controller.handle_pointer_click(next.x + next.w / 2.0F, next.y + next.h / 2.0F);
  CHECK(rig.current_id() != first);
  CHECK(controller.state().overlay_visible);

  const ui::Rect drawer = widget_rect(controller, "presets_drawer");
  controller.handle_pointer_click(drawer.x + 1.0F, drawer.y + 1.0F);
  CHECK(controller.state().preset_drawer_open);

  // Clicking a preset-drawer row jumps directly to that preset, keeps the overlay/drawer open,
  // and leaves the catalog row order unchanged.
  REQUIRE(controller.state().drawer_presets.size() >= 2);
  const std::vector<std::string> order_before = controller.state().drawer_presets;
  const std::string before_row_click = rig.current_id();
  const std::size_t target_idx =
      (controller.state().drawer_presets[0] == controller.state().preset_name) ? 1U : 0U;
  const std::string expected_name = controller.state().drawer_presets[target_idx];
  const ui::Rect target_row = widget_rect(controller, "drawer_item_" + std::to_string(target_idx));
  controller.handle_pointer_click(target_row.x + target_row.w / 2.0F,
                                  target_row.y + target_row.h / 2.0F);
  CHECK(controller.state().overlay_visible);
  CHECK(controller.state().preset_drawer_open);
  CHECK(rig.current_id() != before_row_click);
  CHECK(controller.state().preset_name == expected_name);
  CHECK(controller.state().drawer_presets == order_before);
  CHECK(rig.engine.loaded_presets().back() == rig.current_id());

  // Previous returns to the preset playing before the drawer row click.
  controller.handle_key(Key::Left);
  CHECK(rig.current_id() == before_row_click);

  controller.handle_pointer_click(drawer.x + 1.0F, drawer.y + 1.0F);
  CHECK_FALSE(controller.state().preset_drawer_open);

  // The middle of a 1280x720 viewport is empty: the visualization itself.
  controller.handle_pointer_click(640.0F, 360.0F);
  CHECK_FALSE(controller.state().overlay_visible);

  // Motion keeps a visible overlay up but never reveals a hidden one.
  controller.handle_pointer_motion();
  CHECK_FALSE(controller.state().overlay_visible);
  controller.handle_key(Key::Space);
  controller.tick(2.5);
  controller.handle_pointer_motion();
  controller.tick(2.5);
  CHECK(controller.state().overlay_visible);
}

TEST_CASE(
    "pin overlay button and shortcut keep overlay visible until unpinned or explicitly hidden",
    "[desktop]") {
  Rig rig;
  DesktopController& controller = rig.controller;
  controller.set_viewport(ui::desktop_viewport());

  // Pressing I pins and reveals the overlay immediately.
  const std::uint64_t rev0 = controller.revision();
  CHECK(controller.handle_key(Key::I) == HostRequest::None);
  CHECK(controller.state().overlay_visible);
  CHECK(controller.state().overlay_pinned);
  CHECK(controller.revision() > rev0);

  // Stays visible indefinitely across ticks.
  for (int i = 0; i < 40; ++i) {
    controller.tick(1.0);
  }
  CHECK(controller.state().overlay_visible);
  CHECK(controller.state().overlay_pinned);

  // Clicking empty visualization space does NOT accidentally hide a pinned overlay.
  controller.handle_pointer_click(640.0F, 360.0F);
  CHECK(controller.state().overlay_visible);
  CHECK(controller.state().overlay_pinned);

  // Clicking the pin_overlay button unpins and restarts the 3s inactivity timer.
  const ui::Rect pin = widget_rect(controller, "pin_overlay");
  const std::uint64_t rev_pinned = controller.revision();
  controller.handle_pointer_click(pin.x + pin.w / 2.0F, pin.y + pin.h / 2.0F);
  CHECK(controller.state().overlay_visible);
  CHECK_FALSE(controller.state().overlay_pinned);
  CHECK(controller.revision() > rev_pinned);

  controller.tick(2.5);
  CHECK(controller.state().overlay_visible);
  controller.tick(0.6);
  CHECK_FALSE(controller.state().overlay_visible);

  // Explicit H or Escape unpins and hides cleanly.
  controller.handle_key(Key::I);
  REQUIRE(controller.state().overlay_pinned);
  controller.handle_key(Key::H);
  CHECK_FALSE(controller.state().overlay_visible);
  CHECK_FALSE(controller.state().overlay_pinned);

  controller.handle_key(Key::I);
  REQUIRE(controller.state().overlay_pinned);
  CHECK(controller.handle_key(Key::Escape) == HostRequest::None);
  CHECK_FALSE(controller.state().overlay_visible);
  CHECK_FALSE(controller.state().overlay_pinned);
}

TEST_CASE(
    "scrollable preset drawer lists all 32+ presets, clamps scroll, and selects scrolled rows",
    "[desktop]") {
  std::vector<core::PresetMetadata> many;
  many.reserve(35);
  for (int i = 0; i < 35; ++i) {
    const std::string idx = std::to_string(i);
    many.push_back({.id = "p" + idx,
                    .name = "Preset " + idx,
                    .path = "p" + idx + ".milk",
                    .tier = core::PresetTier::TvSafe});
  }
  ports::FixedClock clock;
  contract::NullVisualizerEngine engine;
  hosts::desktop::BuiltinPresetRepository repository(many);
  app::Session session(clock, nullptr, &engine, &repository);
  session.start();
  session.tick({0, 1280, 720});

  DesktopController controller;
  controller.set_viewport(ui::desktop_viewport());
  controller.bind_director(&session.director());

  // Scrolling while drawer is closed is a no-op.
  const std::uint64_t closed_rev = controller.revision();
  controller.scroll_drawer(100.0F);
  CHECK(controller.revision() == closed_rev);
  CHECK(controller.state().drawer_scroll_offset == 0.0F);

  controller.handle_key(Key::D);
  REQUIRE(controller.state().preset_drawer_open);
  REQUIRE(controller.state().drawer_presets.size() == 35);

  const ui::LayoutResult initial_layout =
      ui::compute_layout(controller.state(), controller.viewport(), ui::InputMode::Pointer);
  REQUIRE(initial_layout.drawer_scroll.max_scroll > 0.0F);
  CHECK(controller.is_point_in_drawer(initial_layout.drawer_scroll.drawer_rect.x + 10.0F,
                                      initial_layout.drawer_scroll.drawer_rect.y + 10.0F));
  CHECK_FALSE(controller.is_point_in_drawer(10.0F, 360.0F));

  // Negative scroll clamps to 0 without bumping revision; NaN is ignored.
  const std::uint64_t rev_top = controller.revision();
  controller.scroll_drawer(-50.0F);
  CHECK(controller.state().drawer_scroll_offset == 0.0F);
  CHECK(controller.revision() == rev_top);
  controller.scroll_drawer(std::numeric_limits<float>::quiet_NaN());
  CHECK(controller.state().drawer_scroll_offset == 0.0F);
  CHECK(controller.revision() == rev_top);

  // Scroll all the way to the bottom and verify the last preset (index 34) is hit-testable.
  controller.scroll_drawer(initial_layout.drawer_scroll.max_scroll + 1000.0F);
  CHECK(controller.state().drawer_scroll_offset ==
        Catch::Approx(initial_layout.drawer_scroll.max_scroll));
  CHECK(controller.revision() > rev_top);

  const std::vector<std::string> original_order = controller.state().drawer_presets;
  const float bottom_scroll = controller.state().drawer_scroll_offset;
  const std::string expected_last_name = controller.state().drawer_presets[34];
  const ui::Rect row34 = widget_rect(controller, "drawer_item_34");
  const ui::LayoutResult scrolled_layout =
      ui::compute_layout(controller.state(), controller.viewport(), ui::InputMode::Pointer);
  // Click inside the visible (clipped) region of row 34.
  const float click_y = std::max(row34.y + 4.0F, scrolled_layout.drawer_scroll.list_rect.y + 4.0F);
  controller.handle_pointer_click(row34.x + row34.w * 0.5F, click_y);
  CHECK(controller.state().preset_name == expected_last_name);
  CHECK(controller.state().drawer_presets == original_order);
  CHECK(controller.state().drawer_scroll_offset == Catch::Approx(bottom_scroll));

  // Scroll back near the top so a row is partially clipped under the header, and verify clicking
  // the header does NOT accidentally select the clipped row behind it.
  controller.scroll_drawer(-bottom_scroll + 20.0F);
  const std::string before_header_click = controller.state().preset_name;
  const ui::Rect header = widget_rect(controller, "drawer_header");
  controller.handle_pointer_click(header.x + header.w * 0.5F, header.y + header.h - 2.0F);
  CHECK(controller.state().preset_name == before_header_click);
  CHECK(controller.state().preset_drawer_open);

  // Closing the drawer resets scroll offset.
  controller.handle_key(Key::D);
  CHECK_FALSE(controller.state().preset_drawer_open);
  CHECK(controller.state().drawer_scroll_offset == 0.0F);
}

TEST_CASE("preset changes preserve scrolled drawer order and offset", "[desktop]") {
  std::vector<core::PresetMetadata> many;
  many.reserve(35);
  for (int i = 0; i < 35; ++i) {
    const std::string idx = std::to_string(i);
    many.push_back({.id = "p" + idx,
                    .name = "Preset " + idx,
                    .path = "p" + idx + ".milk",
                    .tier = core::PresetTier::TvSafe});
  }
  ports::FixedClock clock(1.0);
  contract::NullVisualizerEngine engine;
  hosts::desktop::BuiltinPresetRepository repository(many);
  app::Session session(clock, nullptr, &engine, &repository);
  session.start();
  session.tick({0, 1280, 720});

  DesktopController controller;
  controller.set_viewport(ui::desktop_viewport());
  controller.bind_director(&session.director());

  controller.handle_key(Key::D);
  REQUIRE(controller.state().preset_drawer_open);
  REQUIRE(controller.state().drawer_presets.size() == 35);
  const std::vector<std::string> catalog_order = controller.state().drawer_presets;
  CHECK(catalog_order[0] == "Preset 0");
  CHECK(catalog_order[34] == "Preset 34");

  // Scroll to the middle of the list.
  controller.scroll_drawer(620.0F);
  const float saved_offset = controller.state().drawer_scroll_offset;
  REQUIRE(saved_offset == Catch::Approx(620.0F));

  // Manual preset advance preserves row order and scroll offset.
  const std::string before_next = controller.state().preset_name;
  controller.handle_key(Key::Right);
  CHECK(controller.state().preset_name != before_next);
  CHECK(controller.state().drawer_presets == catalog_order);
  CHECK(controller.state().drawer_scroll_offset == Catch::Approx(saved_offset));

  // Auto-advance (advancing Session past 20 s) also preserves row order and scroll offset.
  const std::string before_auto = controller.state().preset_name;
  for (int sec = 0; sec < 25; ++sec) {
    session.tick({0, 1280, 720});
    controller.tick(1.0);
  }
  CHECK(controller.state().preset_name != before_auto);
  CHECK(controller.state().drawer_presets == catalog_order);
  CHECK(controller.state().drawer_scroll_offset == Catch::Approx(saved_offset));

  // Tapping a visible scrolled row selects that exact preset without moving the list.
  const ui::LayoutResult layout =
      ui::compute_layout(controller.state(), controller.viewport(), ui::InputMode::Pointer);
  std::size_t target_idx = 0;
  ui::Rect target_rect{};
  bool found_visible = false;
  for (const ui::WidgetBox& w : layout.widgets) {
    if (w.id.starts_with("drawer_item_") && w.label != controller.state().preset_name &&
        w.rect.y >= layout.drawer_scroll.list_rect.y &&
        w.rect.y + w.rect.h <=
            layout.drawer_scroll.list_rect.y + layout.drawer_scroll.list_rect.h) {
      target_idx = static_cast<std::size_t>(std::stoul(w.id.substr(12)));
      target_rect = w.rect;
      found_visible = true;
      break;
    }
  }
  REQUIRE(found_visible);
  REQUIRE(target_idx > 0U);
  controller.handle_pointer_click(target_rect.x + target_rect.w * 0.5F,
                                  target_rect.y + target_rect.h * 0.5F);
  CHECK(controller.state().preset_name == catalog_order[target_idx]);
  CHECK(session.director().current_preset()->id == "p" + std::to_string(target_idx));
  CHECK(controller.state().drawer_presets == catalog_order);
  CHECK(controller.state().drawer_scroll_offset == Catch::Approx(saved_offset));

  // Active highlight moves to the selected row in the layout.
  const ui::LayoutResult after_select =
      ui::compute_layout(controller.state(), controller.viewport(), ui::InputMode::Pointer);
  const std::string selected_id = "drawer_item_" + std::to_string(target_idx);
  bool selected_row_active = false;
  for (const ui::WidgetBox& w : after_select.widgets) {
    if (w.id == selected_id) {
      selected_row_active = w.active;
    }
  }
  CHECK(selected_row_active);
}

TEST_CASE("controller revision only changes with overlay content", "[desktop]") {
  DesktopController controller;
  const std::uint64_t start = controller.revision();
  controller.tick(1.0 / 60.0);
  CHECK(controller.revision() == start);
  controller.handle_key(Key::H);
  CHECK(controller.revision() > start);
  const std::uint64_t shown = controller.revision();
  controller.set_frame_stats(controller.state().fps, controller.state().internal_scale);
  CHECK(controller.revision() == shown);
  controller.set_frame_stats(30.0F, 1.0F);
  CHECK(controller.revision() > shown);
}

TEST_CASE("overlay layer draws only when visible and re-rasterizes on change", "[desktop]") {
  DesktopController controller;
  controller.set_viewport(ui::desktop_viewport());
  hosts::desktop::OverlayLayer layer;

  CHECK(layer.refresh(controller.state(), controller.viewport(), controller.revision()));
  CHECK_FALSE(layer.has_content());

  controller.handle_key(Key::H);
  CHECK(layer.refresh(controller.state(), controller.viewport(), controller.revision()));
  CHECK(layer.has_content());
  CHECK(layer.image().width == 1280);
  // Translucent panels preserve partial alpha (< 255) over the transparent overlay layer.
  bool has_translucent_pixel = false;
  for (std::size_t i = 3; i < layer.image().rgba.size(); i += 4) {
    if (layer.image().rgba[i] > 0U && layer.image().rgba[i] < 255U) {
      has_translucent_pixel = true;
      break;
    }
  }
  CHECK(has_translucent_pixel);
  CHECK_FALSE(layer.refresh(controller.state(), controller.viewport(), controller.revision()));

  // Same size and revision, but a new density, input mode, or text scale re-rasterizes.
  ui::Viewport dense = controller.viewport();
  dense.density_scale = 2.0F;
  CHECK(layer.refresh(controller.state(), dense, controller.revision()));
  CHECK_FALSE(layer.refresh(controller.state(), dense, controller.revision()));
  CHECK(layer.refresh(controller.state(), dense, controller.revision(), ui::InputMode::Touch));
  CHECK_FALSE(
      layer.refresh(controller.state(), dense, controller.revision(), ui::InputMode::Touch));
  dense.text_scale = 1.2F;
  CHECK(layer.refresh(controller.state(), dense, controller.revision(), ui::InputMode::Touch));
}

TEST_CASE("overlay raster shrinks only for dense viewports past the long-edge cap", "[desktop]") {
  using hosts::desktop::overlay_raster_size;
  // Desktop and 1x screens keep a full-resolution raster.
  const auto desktop = overlay_raster_size(ui::desktop_viewport());
  CHECK((desktop.width == 1280U && desktop.height == 720U));
  const auto plain_4k = overlay_raster_size({"4k", 3840, 2160, 1.0F, false});
  CHECK((plain_4k.width == 3840U && plain_4k.height == 2160U));
  const auto small_dense = overlay_raster_size({"small", 800, 1000, 3.0F, false});
  CHECK((small_dense.width == 800U && small_dense.height == 1000U));

  // SM-F966B main display: 1968x2184 at density 2.625 caps the long edge at 1024 (17.2 MB -> 3.8
  // MB).
  const ui::Viewport fold{"android", 1968, 2184, 2.625F, false};
  const auto folded = overlay_raster_size(fold);
  CHECK(folded.height == hosts::desktop::kOverlayRasterMaxEdge);
  CHECK(folded.width == 923U);
  const double full_bytes = 1968.0 * 2184.0 * 4.0;
  const double raster_bytes = static_cast<double>(folded.width) * folded.height * 4.0;
  CHECK(full_bytes / raster_bytes >= 4.0);

  // Never below one pixel per dp: a 2x 4K screen rasterizes at 1920x1080, not at the cap.
  const auto retina = overlay_raster_size({"retina", 3840, 2160, 2.0F, false});
  CHECK((retina.width == 1920U && retina.height == 1080U));

  // A zero-height dense viewport keeps its (empty) size instead of growing a 1 px row.
  const auto empty = overlay_raster_size({"empty", 2000, 0, 3.0F, false});
  CHECK((empty.width == 2000U && empty.height == 0U));
}

TEST_CASE("scaled overlay raster lines up with the full-viewport layout and hit tests",
          "[desktop]") {
  Rig rig;
  DesktopController& controller = rig.controller;
  const ui::Viewport fold{"android", 1968, 2184, 2.625F, false};
  controller.set_viewport(fold);
  controller.set_input_mode(ui::InputMode::Touch);
  controller.handle_key(Key::H);
  REQUIRE(controller.state().overlay_visible);

  hosts::desktop::OverlayLayer layer;
  REQUIRE(layer.refresh(controller.state(), controller.viewport(), controller.revision(),
                        ui::InputMode::Touch));
  const ui::RgbaImage& small = layer.image();
  REQUIRE(small.width == 923U);
  REQUIRE(small.height == 1024U);
  REQUIRE(layer.has_content());
  CHECK_FALSE(layer.refresh(controller.state(), controller.viewport(), controller.revision(),
                            ui::InputMode::Touch));

  // The reference: the same overlay at full resolution.
  ui::RgbaImage full = ui::make_solid_image(fold.width, fold.height, {0, 0, 0, 0});
  ui::SoftwareOverlayRenderer(full).render_overlay(controller.state(), fold, ui::InputMode::Touch);

  const float sx = static_cast<float>(small.width) / static_cast<float>(fold.width);
  const float sy = static_cast<float>(small.height) / static_cast<float>(fold.height);
  const auto pixel = [](const ui::RgbaImage& img, float x, float y) {
    const std::size_t i =
        (static_cast<std::size_t>(y) * img.width + static_cast<std::size_t>(x)) * 4U;
    return std::array<std::uint8_t, 4>{img.rgba[i], img.rgba[i + 1], img.rgba[i + 2],
                                       img.rgba[i + 3]};
  };

  // Every button's fill (between border and label) lands where the hit test expects it.
  const ui::LayoutResult layout =
      ui::compute_layout(controller.state(), fold, ui::InputMode::Touch);
  std::size_t buttons = 0;
  for (const ui::WidgetBox& w : layout.widgets) {
    if (!w.touch_target) {
      continue;
    }
    ++buttons;
    const float x = w.rect.x + w.rect.w * 0.5F;
    const float y = w.rect.y + w.rect.h * 0.15F;
    INFO(w.id);
    CHECK(pixel(small, x * sx, y * sy) == pixel(full, x, y));
    CHECK(pixel(small, x * sx, y * sy)[3] > 0U);
  }
  CHECK(buttons >= 6U);
  // The visualization between the top bar and the dock stays clear in both.
  CHECK(pixel(full, 984.0F, 1200.0F)[3] == 0U);
  CHECK(pixel(small, 984.0F * sx, 1200.0F * sy)[3] == 0U);

  // A tap where the scaled raster shows NEXT, mapped back to viewport pixels, presses NEXT.
  const auto next = std::find_if(layout.widgets.begin(), layout.widgets.end(),
                                 [](const ui::WidgetBox& w) { return w.id == "next"; });
  REQUIRE(next != layout.widgets.end());
  const float raster_x = std::round((next->rect.x + next->rect.w * 0.5F) * sx);
  const float raster_y = std::round((next->rect.y + next->rect.h * 0.5F) * sy);
  const std::string before = rig.current_id();
  controller.handle_pointer_click(raster_x / sx, raster_y / sy);
  CHECK(rig.current_id() != before);
}

TEST_CASE("frame stats only bump the revision when the printed HUD text changes", "[desktop]") {
  Rig rig;
  DesktopController& controller = rig.controller;
  controller.handle_key(Key::H);
  controller.set_frame_stats(59.6F, 0.75F);
  const std::uint64_t revision = controller.revision();
  CHECK(controller.state().fps == 60.0F);

  controller.set_frame_stats(60.4F, 0.7504F);
  CHECK(controller.revision() == revision);
  CHECK(controller.state().fps == 60.0F);
  CHECK(controller.state().internal_scale == 0.75F);

  controller.set_frame_stats(58.4F, 0.75F);
  CHECK(controller.revision() == revision + 1U);
  CHECK(controller.state().fps == 58.0F);
}

TEST_CASE("frame cost is the larger of tick CPU time and the newest GPU time", "[desktop]") {
  hosts::desktop::FrameCostTracker cost;
  CHECK(cost.cost_ms(3.0) == 3.0);
  CHECK(cost.cost_ms(std::numeric_limits<double>::quiet_NaN()) == 0.0);

  cost.add_gpu_sample(12.0);
  CHECK(cost.cost_ms(3.0) == 12.0);
  // No new GPU result yet: the newest one is held.
  cost.add_gpu_sample(std::nullopt);
  CHECK(cost.cost_ms(3.0) == 12.0);
  CHECK(cost.cost_ms(20.0) == 20.0);
  cost.add_gpu_sample(-1.0);
  cost.add_gpu_sample(std::numeric_limits<double>::infinity());
  CHECK(cost.cost_ms(1.0) == 12.0);

  // A reset forgets the held GPU time.
  cost.reset();
  CHECK(cost.cost_ms(1.0) == 1.0);
  cost.add_gpu_sample(6.0);
  CHECK(cost.cost_ms(1.0) == 6.0);
}

TEST_CASE("GPU query ring skips frames when full and drains discarded results unused",
          "[desktop]") {
  hosts::desktop::GpuQueryRing ring(2);
  CHECK_FALSE(ring.next_to_collect().has_value());
  CHECK(ring.begin() == std::optional<std::size_t>{0});
  CHECK_FALSE(ring.begin().has_value());           // Already open.
  CHECK_FALSE(ring.next_to_collect().has_value()); // The open query has no result yet.
  ring.end();
  CHECK(ring.begin() == std::optional<std::size_t>{1});
  ring.end();
  CHECK_FALSE(ring.begin().has_value()); // Both in flight: this frame goes unmeasured.
  CHECK_FALSE(ring.active());
  REQUIRE(ring.next_to_collect() == std::optional<std::size_t>{0});
  CHECK(ring.collect());

  // Discarding covers the closed query still in flight and the open one, not later ones.
  CHECK(ring.begin() == std::optional<std::size_t>{0});
  ring.discard_in_flight();
  ring.end();
  REQUIRE(ring.next_to_collect() == std::optional<std::size_t>{1});
  CHECK_FALSE(ring.collect());
  REQUIRE(ring.next_to_collect() == std::optional<std::size_t>{0});
  CHECK_FALSE(ring.collect());
  CHECK(ring.begin() == std::optional<std::size_t>{1});
  ring.end();
  REQUIRE(ring.next_to_collect() == std::optional<std::size_t>{1});
  CHECK(ring.collect());
  CHECK_FALSE(ring.next_to_collect().has_value());
  CHECK_FALSE(ring.collect());
}

namespace {

// The host frame loop against a GPU whose results arrive 3 frames late and whose frame time is
// 18 ms at full scale, falling with the pixel count (13.8 ms at 0.875, between the watermarks).
// Returns the lowest scale the governor reached in 200 frames.
float lowest_simulated_scale(bool discard_on_scale_change) {
  constexpr int kLatency = 3;
  constexpr std::size_t kSlots = 4; // GpuFrameTimer::kQueriesInFlight
  app::AdaptiveResolutionGovernor governor;
  hosts::desktop::GpuQueryRing ring(kSlots);
  hosts::desktop::FrameCostTracker cost;
  std::array<double, kSlots> result_ms{};
  std::array<int, kSlots> ready_at{};
  double frame_cost_ms = 0.0;
  float lowest = governor.current().scale;
  for (int frame = 0; frame < 200; ++frame) {
    std::optional<double> newest;
    while (const auto slot = ring.next_to_collect()) {
      if (ready_at[*slot] > frame) {
        break;
      }
      if (ring.collect()) {
        newest = result_ms[*slot];
      }
    }
    cost.add_gpu_sample(newest);
    const auto slot = ring.begin();
    const float scale_before = governor.current().scale;
    governor.observe(static_cast<float>(frame_cost_ms)); // Session::tick, then render.
    const float scale = governor.current().scale;
    lowest = std::min(lowest, scale);
    if (slot) {
      result_ms[*slot] = 18.0 * scale * scale;
      ready_at[*slot] = frame + kLatency;
    }
    ring.end();
    frame_cost_ms = cost.cost_ms(2.0);
    if (discard_on_scale_change && scale != scale_before) {
      ring.discard_in_flight();
      cost.reset();
      frame_cost_ms = 0.0;
    }
  }
  return lowest;
}

} // namespace

TEST_CASE("discarding in-flight GPU results on a scale change prevents a cascading step-down",
          "[desktop]") {
  // Kept, the full-scale frames still in flight at the step-down fill the new window's p95 and
  // force a second step the lighter scale never needed.
  CHECK(lowest_simulated_scale(false) < 0.875F);
  CHECK(lowest_simulated_scale(true) == 0.875F);
}

TEST_CASE("SteadyClock clamps stalls to one 0.25s step with no catch-up burst", "[desktop]") {
  using namespace std::chrono;
  const steady_clock::time_point t0 = steady_clock::now();
  hosts::desktop::SteadyClock clock(t0);

  const core::FrameTime f1 = clock.tick_at(t0 + milliseconds(16));
  CHECK(f1.delta_seconds == Catch::Approx(0.016));
  CHECK(f1.seconds == Catch::Approx(0.016));
  CHECK(f1.frame_index == 1U);

  // A 2-second stall produces one clamped 0.25s step.
  const core::FrameTime f2 = clock.tick_at(t0 + milliseconds(2016));
  CHECK(f2.delta_seconds == Catch::Approx(0.25));
  CHECK(f2.seconds == Catch::Approx(0.266));
  CHECK(f2.frame_index == 2U);

  // The immediately following 16ms frame advances by 16ms, not another 0.25s catch-up step.
  const core::FrameTime f3 = clock.tick_at(t0 + milliseconds(2032));
  CHECK(f3.delta_seconds == Catch::Approx(0.016));
  CHECK(f3.seconds == Catch::Approx(0.282));
  CHECK(f3.frame_index == 3U);

  // Non-increasing timestamps clamp to 0.
  const core::FrameTime f4 = clock.tick_at(t0 + milliseconds(2032));
  CHECK(f4.delta_seconds == Catch::Approx(0.0));
  CHECK(f4.seconds == Catch::Approx(0.282));
  CHECK(f4.frame_index == 4U);
}

TEST_CASE("desktop CLI defaults and flags", "[desktop][cli]") {
  const auto defaults = parse({});
  REQUIRE(defaults.options);
  CHECK_FALSE(defaults.options->selftest);
  CHECK(defaults.options->fullscreen);
  CHECK(defaults.options->frames == 120);
  CHECK(defaults.options->width == 640);
  CHECK(defaults.options->height == 360);
  CHECK_FALSE(defaults.options->width_given);
  CHECK_FALSE(defaults.options->height_given);
  CHECK(hosts::desktop::effective_window_width(*defaults.options) == 1280U);
  CHECK(hosts::desktop::effective_window_height(*defaults.options) == 720U);
  CHECK(defaults.options->engine == hosts::desktop::EngineChoice::Auto);
  CHECK(defaults.options->out == "out/desktop_selftest.json");
  CHECK_FALSE(defaults.options->out_given);

  const auto full = parse({"--selftest", "--frames",   "30",           "--width",   "320",
                           "--height",   "180",        "--audio",      "synthetic", "--engine",
                           "native",     "--manifest", "m.json",       "--prefs",   "p.json",
                           "--out",      "o.json",     "--screenshot", "s.png",     "--windowed"});
  REQUIRE(full.options);
  const hosts::desktop::DesktopCliOptions& o = *full.options;
  CHECK(o.selftest);
  CHECK(o.frames == 30);
  CHECK(o.frames_given);
  CHECK(o.width == 320);
  CHECK(o.height == 180);
  CHECK(o.width_given);
  CHECK(o.height_given);
  CHECK(hosts::desktop::effective_window_width(o) == 320U);
  CHECK(hosts::desktop::effective_window_height(o) == 180U);

  // Passing only one dimension keeps the window default on the other axis.
  const auto width_only = parse({"--width", "1920"});
  REQUIRE(width_only.options);
  CHECK(width_only.options->width_given);
  CHECK_FALSE(width_only.options->height_given);
  CHECK(hosts::desktop::effective_window_width(*width_only.options) == 1920U);
  CHECK(hosts::desktop::effective_window_height(*width_only.options) == 720U);

  const auto height_only = parse({"--height", "1080"});
  REQUIRE(height_only.options);
  CHECK_FALSE(height_only.options->width_given);
  CHECK(height_only.options->height_given);
  CHECK(hosts::desktop::effective_window_width(*height_only.options) == 1280U);
  CHECK(hosts::desktop::effective_window_height(*height_only.options) == 1080U);
  CHECK(o.audio == "synthetic");
  CHECK(o.engine == hosts::desktop::EngineChoice::Native);
  CHECK(o.manifest == std::filesystem::path("m.json"));
  CHECK(o.prefs == std::filesystem::path("p.json"));
  CHECK(o.out == "o.json");
  CHECK(o.out_given);
  CHECK(o.screenshot == std::filesystem::path("s.png"));
  CHECK_FALSE(o.fullscreen);

  const auto last_wins = parse({"--windowed", "--fullscreen"});
  REQUIRE(last_wins.options);
  CHECK(last_wins.options->fullscreen);
}

TEST_CASE("desktop CLI rejects malformed and out-of-range values", "[desktop][cli]") {
  for (const std::string_view bad :
       {"-5", "0", "abc", "12x", "", " 5", "+5", "1.5", "99999999999999999999"}) {
    INFO("value: '" << bad << "'");
    CHECK_FALSE(parse({"--frames", bad}).options);
    CHECK_FALSE(parse({"--width", bad}).options);
    CHECK_FALSE(parse({"--height", bad}).options);
  }
  CHECK_FALSE(parse({"--width", "8"}).options);
  CHECK_FALSE(parse({"--height", "20000"}).options);
  CHECK_FALSE(parse({"--frames"}).options);
  CHECK_FALSE(parse({"--engine", "vulkan"}).options);
  CHECK_FALSE(parse({"--bogus"}).options);
  CHECK_FALSE(parse({"--prefs", "p.json"}).options);
  const auto error = parse({"--frames", "-1"});
  CHECK(error.error.find("--frames") != std::string::npos);

  CHECK(hosts::desktop::parse_bounded_u32("16", 16, 16) == 16U);
  CHECK_FALSE(hosts::desktop::parse_bounded_u32("17", 16, 16));
}

TEST_CASE("selftest report evaluation and JSON", "[desktop]") {
  using hosts::desktop::SelftestReport;
  const hosts::desktop::FramePercentiles p =
      hosts::desktop::frame_percentiles({5.0, 1.0, 3.0, 2.0, 4.0});
  CHECK(p.p50_ms == 3.0);
  CHECK(p.p95_ms == 5.0);
  CHECK(p.p99_ms == 5.0);
  CHECK(hosts::desktop::frame_percentiles({}).p50_ms == 0.0);

  SelftestReport good;
  good.engine = "native";
  good.frames_requested = 30;
  good.frames_rendered = 30;
  good.presets_loaded = 2;
  good.timing = p;
  good.final_scale = 1.0;
  good.overlay_hidden_frames = 20;
  good.overlay_visible_frames = 10;
  good.overlay_drawn_frames = 10;
  good.non_black_frames = 30;
  good.starts_pure_fullscreen = true;
  good.escape_quits_when_hidden = true;
  CHECK(hosts::desktop::evaluate_selftest(good));
  const std::string json = hosts::desktop::selftest_json(good);
  for (const char* key :
       {"\"status\": \"pass\"", "\"engine\"", "\"frames_rendered\": 30", "\"p50_ms\"", "\"p95_ms\"",
        "\"p99_ms\"", "\"final_scale\"", "\"overlay_hidden_frames\": 20",
        "\"non_black_frames\": 30", "\"audio_source\""}) {
    INFO(key);
    CHECK(json.find(key) != std::string::npos);
  }

  SelftestReport black = good;
  black.non_black_frames = 0;
  CHECK_FALSE(hosts::desktop::evaluate_selftest(black));

  SelftestReport nan = good;
  nan.timing.p95_ms = std::numeric_limits<double>::quiet_NaN();
  CHECK_FALSE(hosts::desktop::evaluate_selftest(nan));
  CHECK(hosts::desktop::selftest_json(nan).find("\"p95_ms\": null") != std::string::npos);

  SelftestReport empty = good;
  empty.frames_rendered = 0;
  CHECK_FALSE(hosts::desktop::evaluate_selftest(empty));

  SelftestReport never_shown = good;
  never_shown.overlay_visible_frames = 0;
  never_shown.overlay_drawn_frames = 0;
  CHECK_FALSE(hosts::desktop::evaluate_selftest(never_shown));
}

TEST_CASE("window telemetry skips the warmup and reports FPS, GPU time, and audio", "[desktop]") {
  hosts::desktop::WindowReport report;
  for (std::uint64_t i = 0; i < hosts::desktop::WindowReport::kWarmupFrames; ++i) {
    report.add_frame(500.0, 400.0, 300.0); // Shader compilation.
  }
  CHECK(hosts::desktop::window_json(report).find("\"fps\": 0.000") != std::string::npos);
  for (int i = 0; i < 10; ++i) {
    // A frame whose GPU result has not arrived yet adds no sample.
    report.add_frame(8.0, 2.0, i % 2 == 0 ? std::optional(1.5) : std::nullopt);
  }
  report.audio_banner = "A \"banner\"";
  report.audio_samples = 8;
  report.audio_nonzero_samples = 6;
  const std::string json = hosts::desktop::window_json(report);
  for (const char* expected :
       {"\"frames_rendered\": 40", "\"fps\": 125.000",
        "\"frame_ms\": {\"samples\": 10, \"p50\": 8.000, \"p95\": 8.000, \"p99\": 8.000}",
        "\"tick_ms\": {\"samples\": 10, \"p50\": 2.000",
        "\"gpu_ms\": {\"samples\": 5, \"p50\": 1.500", "\"banner\": \"A \\\"banner\\\"\"",
        "\"nonzero_ratio\": 0.750"}) {
    INFO(expected << " in " << json);
    CHECK(json.find(expected) != std::string::npos);
  }
}

TEST_CASE("metered audio passes samples through and measures the signal", "[desktop]") {
  core::WavData clip;
  clip.channels = 2;
  clip.samples = {0.0F, 0.25F, -0.5F, 0.0F};
  ports::MemoryAudioSource inner(clip, "clip");
  hosts::desktop::MeteredAudioSource meter(inner);
  CHECK(meter.info().name == "clip");
  std::array<float, 8> out{9.0F, 9.0F, 9.0F, 9.0F, 9.0F, 9.0F, 9.0F, 9.0F};
  CHECK(meter.read(out) == 4);
  CHECK(out[2] == -0.5F);
  CHECK(meter.read(out) == 0);
  CHECK(meter.samples() == 4);
  CHECK(meter.nonzero_samples() == 2);
  CHECK(meter.peak() == 0.5F);
}

TEST_CASE("looping audio replays its clip and resolving repository fixes paths", "[desktop]") {
  core::WavData clip;
  clip.sample_rate = 48000;
  clip.channels = 2;
  clip.samples = {0.1F, 0.1F, 0.2F, 0.2F, 0.3F, 0.3F};
  hosts::desktop::LoopingAudioSource source(
      std::make_unique<ports::MemoryAudioSource>(clip, "clip"));
  std::array<float, 10> out{};
  CHECK(source.read(out) == 10);
  CHECK(out[6] == 0.1F); // Wrapped back to the first frame.
  CHECK(source.info().name == "clip");

  const core::WavData synthetic = hosts::desktop::make_synthetic_audio(1.0);
  CHECK(synthetic.frame_count() == 48000);

  auto inner = std::make_unique<hosts::desktop::BuiltinPresetRepository>(test_presets());
  hosts::desktop::PathResolvingRepository resolving(std::move(inner), "presets");
  const std::vector<core::PresetMetadata> presets = resolving.list_presets();
  REQUIRE(presets.size() == 3);
  CHECK(std::filesystem::path(presets[0].path) == std::filesystem::path("presets") / "a.milk");
}

TEST_CASE("a preset pack next to the executable is found", "[desktop]") {
  namespace fs = std::filesystem;
  const fs::path dir = fs::temp_directory_path() / "spectrae_bundled_manifest_test";
  fs::remove_all(dir);
  fs::create_directories(dir / "presets");

  CHECK_FALSE(hosts::desktop::bundled_manifest(dir).has_value());
  CHECK_FALSE(hosts::desktop::bundled_manifest({}).has_value());

  std::ofstream(dir / "presets" / "manifest.json") << "{}";
  CHECK(hosts::desktop::bundled_manifest(dir) == dir / "presets" / "manifest.json");
  fs::remove_all(dir);
}
