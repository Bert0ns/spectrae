#include "app/session.hpp"
#include "hosts/desktop/desktop_cli.hpp"
#include "hosts/desktop/overlay_layer.hpp"
#include "ports/i_clock.hpp"
#include "ports/i_settings_store.hpp"
#include "shell/controller.hpp"
#include "shell/host_support.hpp"
#include "shell/settings_keeper.hpp"
#include "ui/layout.hpp"
#include "ui/layout_lint.hpp"
#include "ui/software_raster.hpp"

#include "contract/fake_media_control.hpp"
#include "contract/null_visualizer_engine.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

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
#include <random>
#include <set>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

using namespace spectrae;
using shell::Controller;
using shell::HostRequest;
using shell::Key;
using shell::KeyBinding;
using ui::UiAction;
using ui::UiMessage;
using ui::UiScreen;

namespace {

std::vector<core::PresetMetadata> test_presets() {
  return {
      {.id = "a", .name = "ALPHA", .path = "a.milk", .tier = core::PresetTier::TvSafe},
      {.id = "b", .name = "BRAVO", .path = "b.milk", .tier = core::PresetTier::DesktopOnly},
      {.id = "c", .name = "CHARLIE", .path = "c.milk", .tier = core::PresetTier::TvSafe},
  };
}

std::vector<core::PresetMetadata> numbered_presets(int count) {
  std::vector<core::PresetMetadata> presets;
  for (int i = 0; i < count; ++i) {
    const std::string idx = std::to_string(i);
    presets.push_back({.id = "p" + idx,
                       .name = "Preset " + idx,
                       .path = "p" + idx + ".milk",
                       .tier = core::PresetTier::TvSafe});
  }
  return presets;
}

// A running session with its first preset loaded, bound to a controller.
struct Rig {
  ports::FixedClock clock;
  contract::NullVisualizerEngine engine;
  shell::BuiltinPresetRepository repository;
  app::Session session{clock, nullptr, &engine, &repository};
  Controller controller;

  explicit Rig(std::vector<core::PresetMetadata> presets = test_presets(),
               double step_seconds = 1.0)
      : clock(step_seconds), repository(std::move(presets)) {
    session.start();
    session.tick({0, 640, 360});
    controller.bind_session(&session);
  }

  [[nodiscard]] app::Director& director() {
    return session.director();
  }

  [[nodiscard]] app::UserLibrary& library() {
    return session.library();
  }

  // Runs session and controller together, one second at a time.
  void run(int seconds) {
    for (int i = 0; i < seconds; ++i) {
      session.tick({0, 640, 360});
      controller.tick(1.0);
    }
  }

  [[nodiscard]] std::string current_id() const {
    const core::PresetMetadata* preset = session.director().current_preset();
    return preset == nullptr ? std::string() : preset->id;
  }
};

ui::Rect widget_rect(const Controller& controller, std::string_view id) {
  const ui::LayoutResult layout =
      ui::compute_layout(controller.state(), controller.viewport(), controller.input_mode());
  for (const ui::WidgetBox& widget : layout.widgets) {
    if (widget.id == id) {
      return widget.rect;
    }
  }
  FAIL("widget not found: " << id);
  return {};
}

HostRequest click(Controller& controller, std::string_view id) {
  const ui::Rect rect = widget_rect(controller, id);
  return controller.handle_pointer_click(rect.x + rect.w / 2.0F, rect.y + rect.h / 2.0F);
}

// Clicks the part of a library chip that is in view.
HostRequest click_chip(Controller& controller, std::string_view id) {
  const ui::Rect chip = widget_rect(controller, id);
  const ui::Rect strip = controller.layout().library_scroll.chips_rect;
  const float left = std::max(chip.x, strip.x);
  const float right = std::min(chip.x + chip.w, strip.x + strip.w);
  REQUIRE(right - left > 16.0F * controller.viewport().density_scale);
  return controller.handle_pointer_click((left + right) / 2.0F, chip.y + chip.h / 2.0F);
}

void open(Controller& controller, UiScreen screen) {
  controller.dispatch(UiAction::OpenScreen, {.screen = screen});
  REQUIRE(controller.state().screen == screen);
}

constexpr std::array kSheets{UiScreen::Library, UiScreen::Mood,        UiScreen::Settings,
                             UiScreen::NoSound, UiScreen::SoundSource, UiScreen::About};

hosts::desktop::CliParseResult parse(std::initializer_list<std::string_view> args) {
  const std::vector<std::string_view> list(args);
  return hosts::desktop::parse_cli(list);
}

} // namespace

TEST_CASE("controller starts as the pure full-screen visualization", "[desktop]") {
  const Controller controller;
  CHECK(controller.state().fullscreen);
  CHECK(controller.state().screen == UiScreen::None);
  CHECK_FALSE(controller.state().has_content());

  const Controller windowed(false);
  CHECK_FALSE(windowed.state().fullscreen);
  CHECK_FALSE(windowed.state().has_content());
}

TEST_CASE("desktop keys map to UiActions and host commands", "[desktop]") {
  using shell::binding_for;
  const auto ui_action = [](Key key) {
    const KeyBinding binding = binding_for(key);
    REQUIRE(binding.kind == KeyBinding::Kind::Ui);
    return binding.action;
  };
  const auto opened = [&](Key key) {
    REQUIRE(ui_action(key) == UiAction::OpenScreen);
    return binding_for(key).args.screen;
  };
  CHECK(ui_action(Key::F) == UiAction::ToggleFullscreen);
  CHECK(ui_action(Key::F11) == UiAction::ToggleFullscreen);
  CHECK(ui_action(Key::H) == UiAction::ToggleOverlay);
  CHECK(ui_action(Key::Space) == UiAction::ShowOverlay);
  CHECK(ui_action(Key::Tab) == UiAction::ShowOverlay);
  CHECK(ui_action(Key::Enter) == UiAction::ShowOverlay);
  CHECK(ui_action(Key::Right) == UiAction::NextPreset);
  CHECK(ui_action(Key::N) == UiAction::NextPreset);
  CHECK(ui_action(Key::Left) == UiAction::PrevPreset);
  CHECK(ui_action(Key::P) == UiAction::PrevPreset);
  CHECK(ui_action(Key::L) == UiAction::ToggleLock);
  CHECK(ui_action(Key::V) == UiAction::ToggleFavorite);
  CHECK(ui_action(Key::Up) == UiAction::ToggleFavorite);
  CHECK(ui_action(Key::B) == UiAction::HideVisual);
  CHECK(ui_action(Key::Z) == UiAction::Undo);
  CHECK(opened(Key::D) == UiScreen::Library);
  CHECK(opened(Key::Down) == UiScreen::Library);
  CHECK(opened(Key::M) == UiScreen::Mood);
  CHECK(opened(Key::S) == UiScreen::Settings);
  CHECK(binding_for(Key::Escape).kind == KeyBinding::Kind::Back);
  CHECK(binding_for(Key::Q).kind == KeyBinding::Kind::Quit);
}

TEST_CASE("Back closes the sheet, then the controls, then the app", "[desktop][screens]") {
  for (const UiScreen sheet : kSheets) {
    for (const bool from_controls : {false, true}) {
      INFO("sheet=" << static_cast<int>(sheet) << " from_controls=" << from_controls);
      Controller controller;
      if (from_controls) {
        controller.handle_key(Key::Space);
        REQUIRE(controller.state().screen == UiScreen::Controls);
      }
      open(controller, sheet);
      CHECK(controller.handle_key(Key::Escape) == HostRequest::None);
      CHECK(controller.state().screen == UiScreen::Controls);
      CHECK(controller.handle_key(Key::Escape) == HostRequest::None);
      CHECK(controller.state().screen == UiScreen::None);
      CHECK(controller.handle_key(Key::Escape) == HostRequest::Quit);
    }
  }

  // Q quits whatever is on screen.
  Controller controller;
  open(controller, UiScreen::Library);
  CHECK(controller.handle_key(Key::Q) == HostRequest::Quit);
}

TEST_CASE("sheets opened from Settings return there, and other sheets do not",
          "[desktop][screens]") {
  for (const UiScreen sheet : kSheets) {
    if (sheet == UiScreen::Settings) {
      continue;
    }
    INFO("sheet=" << static_cast<int>(sheet));
    const bool returns =
        sheet == UiScreen::Mood || sheet == UiScreen::SoundSource || sheet == UiScreen::About;
    Controller controller;
    open(controller, UiScreen::Settings);
    open(controller, sheet);
    controller.handle_key(Key::Escape);
    CHECK(controller.state().screen == (returns ? UiScreen::Settings : UiScreen::Controls));
    if (returns) {
      controller.handle_key(Key::Escape);
      CHECK(controller.state().screen == UiScreen::Controls);
    }
  }

  // One level only: from a sheet over Settings to another sheet, and out.
  Controller controller;
  open(controller, UiScreen::Settings);
  open(controller, UiScreen::About);
  open(controller, UiScreen::Mood);
  controller.handle_key(Key::Escape);
  CHECK(controller.state().screen == UiScreen::Controls);

  // Leaving everything forgets the way back.
  open(controller, UiScreen::Settings);
  open(controller, UiScreen::Mood);
  controller.handle_key(Key::H);
  CHECK(controller.state().screen == UiScreen::None);
  open(controller, UiScreen::Mood);
  controller.handle_key(Key::Escape);
  CHECK(controller.state().screen == UiScreen::Controls);
}

TEST_CASE("the key of an open sheet closes it", "[desktop][screens]") {
  Controller controller;
  for (const auto& [key, screen] :
       {std::pair{Key::D, UiScreen::Library}, std::pair{Key::M, UiScreen::Mood},
        std::pair{Key::S, UiScreen::Settings}}) {
    controller.handle_key(key);
    CHECK(controller.state().screen == screen);
    controller.handle_key(key);
    CHECK(controller.state().screen == UiScreen::Controls);
  }
}

TEST_CASE("the first-run screen only lets the user accept, resize, or leave",
          "[desktop][screens]") {
  Rig rig;
  Controller& controller = rig.controller;
  open(controller, UiScreen::FirstRun);
  const std::string playing = rig.current_id();
  for (const Key key : {Key::H, Key::Space, Key::N, Key::P, Key::L, Key::V, Key::B, Key::Z, Key::D,
                        Key::M, Key::S, Key::Right, Key::Up, Key::Down}) {
    CHECK(controller.handle_key(key) == HostRequest::None);
  }
  CHECK(controller.state().screen == UiScreen::FirstRun);
  CHECK(rig.current_id() == playing);
  CHECK_FALSE(rig.director().is_locked());
  CHECK(controller.handle_key(Key::F) == HostRequest::ApplyFullscreen);
  CHECK(controller.handle_pointer_click(2.0F, 2.0F) == HostRequest::None);
  controller.tick(600.0);
  CHECK(controller.state().screen == UiScreen::FirstRun);
  CHECK(controller.handle_key(Key::Escape) == HostRequest::Quit);

  controller.dispatch(UiAction::CloseScreen);
  CHECK(controller.state().screen == UiScreen::None);
  CHECK(controller.state().message == UiMessage::FirstRunHint);
  controller.tick(2.3);
  CHECK(controller.state().message == UiMessage::None);

  controller.set_viewport(ui::tv_viewport());
  open(controller, UiScreen::FirstRun);
  controller.dispatch(UiAction::CloseScreen);
  CHECK(controller.state().message == UiMessage::None); // A TV has no tap to explain.
}

TEST_CASE("the controls hide after 5 seconds, 8 on TV", "[desktop][overlay]") {
  for (const bool tv : {false, true}) {
    INFO("tv=" << tv);
    const double timeout = tv ? 8.0 : 5.0;
    Controller controller;
    controller.set_viewport(tv ? ui::tv_viewport() : ui::desktop_viewport());
    controller.handle_key(Key::Space);
    controller.tick(timeout - 0.1);
    CHECK(controller.state().overlay_visible());
    controller.handle_pointer_motion(1.0F, 1.0F); // Restarts the timeout.
    controller.tick(timeout - 0.1);
    CHECK(controller.state().overlay_visible());
    controller.tick(0.2);
    CHECK_FALSE(controller.state().overlay_visible());
    controller.handle_pointer_motion(1.0F, 1.0F);
    CHECK_FALSE(controller.state().overlay_visible());
  }

  // H toggles, Space only shows.
  Controller controller;
  controller.handle_key(Key::H);
  CHECK(controller.state().screen == UiScreen::Controls);
  controller.handle_key(Key::Space);
  CHECK(controller.state().screen == UiScreen::Controls);
  controller.handle_key(Key::H);
  CHECK(controller.state().screen == UiScreen::None);
}

TEST_CASE("in full screen a mouse move shows the cursor for 2 seconds", "[desktop][overlay]") {
  Controller controller;
  CHECK_FALSE(controller.cursor_visible());

  controller.handle_pointer_motion(1.0F, 1.0F);
  CHECK(controller.cursor_visible());
  CHECK_FALSE(controller.state().overlay_visible());

  controller.tick(1.5);
  controller.handle_pointer_motion(2.0F, 2.0F); // Counts again from the last movement.
  controller.tick(1.5);
  CHECK(controller.cursor_visible());
  controller.tick(0.5);
  CHECK_FALSE(controller.cursor_visible());
}

TEST_CASE("the cursor stays with the controls, an Undo, and out of full screen",
          "[desktop][overlay]") {
  Rig rig;
  Controller& controller = rig.controller;
  controller.handle_key(Key::Tab);
  controller.tick(
      3.0); // Longer than a mouse move keeps the cursor, shorter than the controls stay.
  REQUIRE(controller.state().screen == UiScreen::Controls);
  CHECK(controller.cursor_visible());

  controller.handle_key(Key::Escape);
  CHECK_FALSE(controller.cursor_visible());
  controller.handle_key(Key::B);
  REQUIRE(ui::offers_undo(controller.state().message));
  controller.tick(3.0);
  CHECK(controller.cursor_visible());

  controller.set_fullscreen(false);
  controller.tick(60.0);
  CHECK(controller.cursor_visible());
}

TEST_CASE("an open sheet stays, pauses the schedule, and restarts auto-hide on closing",
          "[desktop][overlay]") {
  for (const UiScreen sheet : kSheets) {
    INFO("sheet=" << static_cast<int>(sheet));
    Rig rig;
    const std::string playing = rig.current_id();
    open(rig.controller, sheet);
    rig.run(120);
    CHECK(rig.controller.state().screen == sheet);
    CHECK(rig.director().is_paused());
    CHECK(rig.current_id() == playing);

    rig.controller.handle_key(Key::Escape);
    CHECK_FALSE(rig.director().is_paused());
    rig.run(4);
    CHECK(rig.controller.state().overlay_visible());
    rig.run(1);
    CHECK_FALSE(rig.controller.state().overlay_visible());
    rig.run(20);
    CHECK(rig.current_id() != playing);
  }
}

TEST_CASE("the fullscreen keys ask the host to act", "[desktop]") {
  Controller controller;
  CHECK(controller.handle_key(Key::F) == HostRequest::ApplyFullscreen);
  CHECK_FALSE(controller.state().fullscreen);
  CHECK(controller.handle_key(Key::F11) == HostRequest::ApplyFullscreen);
  CHECK(controller.state().fullscreen);
  CHECK_FALSE(controller.state().overlay_visible());
}

TEST_CASE("preset keys drive the director without revealing the controls", "[desktop]") {
  Rig rig;
  const ui::UiState& state = rig.controller.state();
  REQUIRE_FALSE(rig.current_id().empty());
  const std::uint64_t hidden_rev = rig.controller.revision();

  const std::string first = rig.current_id();
  rig.controller.handle_key(Key::Right);
  CHECK(rig.current_id() != first);
  rig.controller.handle_key(Key::Left);
  CHECK(rig.current_id() == first);
  rig.controller.handle_key(Key::L);
  CHECK(rig.director().is_locked());
  // Nothing on screen, so nothing to draw again.
  CHECK(rig.controller.revision() == hidden_rev);
  CHECK(state.screen == UiScreen::None);

  rig.controller.handle_key(Key::Up);
  CHECK(rig.director().current_preset()->favorite);
  CHECK(state.screen == UiScreen::None);
  rig.controller.handle_key(Key::V);
  CHECK_FALSE(rig.director().current_preset()->favorite);
  CHECK(state.screen == UiScreen::None);

  const std::string hidden = rig.current_id();
  rig.controller.handle_key(Key::B);
  CHECK(rig.current_id() != hidden);
  CHECK(rig.director().catalog().find(hidden)->banned);
  CHECK(state.screen == UiScreen::None);
  rig.controller.handle_key(Key::Z);
  CHECK(rig.current_id() == hidden);
  CHECK(state.screen == UiScreen::None);

  // Showing the controls syncs the director's latest state at once.
  rig.controller.handle_key(Key::H);
  CHECK(state.screen == UiScreen::Controls);
  CHECK(state.visual_id == hidden);
  CHECK(state.title == rig.director().current_preset()->name);
  CHECK(state.locked);
  CHECK(rig.controller.revision() > hidden_rev);
}

TEST_CASE("messages show one at a time, for their own time", "[desktop][messages]") {
  Rig rig;
  Controller& controller = rig.controller;
  const ui::UiState& state = controller.state();

  controller.dispatch(UiAction::LikeOnly);
  CHECK(state.message == UiMessage::Liked);
  CHECK(state.heart);
  controller.tick(0.6);
  CHECK(state.heart);
  controller.tick(0.2);
  CHECK_FALSE(state.heart);
  controller.tick(1.3);
  CHECK(state.message == UiMessage::Liked);
  controller.tick(0.2);
  CHECK(state.message == UiMessage::None);

  // LikeOnly never takes a like away; the toggle does.
  controller.dispatch(UiAction::LikeOnly);
  CHECK(rig.director().current_preset()->favorite);
  CHECK(state.message == UiMessage::None);
  controller.handle_key(Key::V);
  CHECK_FALSE(rig.director().current_preset()->favorite);
  CHECK(state.message == UiMessage::Unliked);
  CHECK_FALSE(state.heart);

  // The next message replaces it and gets its full time.
  controller.tick(2.0);
  controller.handle_key(Key::V);
  CHECK(state.message == UiMessage::Liked);
  controller.tick(2.0);
  CHECK(state.message == UiMessage::Liked);

  // Opening a sheet clears the message.
  open(controller, UiScreen::Settings);
  CHECK(state.message == UiMessage::None);
  CHECK_FALSE(state.heart);
}

TEST_CASE("hiding a visual leaves Settings and offers Undo", "[desktop][messages]") {
  Rig rig;
  Controller& controller = rig.controller;
  const ui::UiState& state = controller.state();
  const std::string hidden = rig.current_id();
  const std::string name = rig.director().current_preset()->name;
  open(controller, UiScreen::Settings);
  controller.dispatch(UiAction::HideVisual);
  CHECK(state.screen == UiScreen::Controls);
  CHECK(state.message == UiMessage::Hidden);
  CHECK(state.custom_message == "Hidden: " + name);
  CHECK(state.hidden_count == 1U);
  CHECK(rig.current_id() != hidden);
  CHECK_FALSE(rig.director().is_paused());

  // Undo pauses auto-hide. The controls go 5 seconds of their own time later.
  controller.tick(5.9);
  CHECK(state.screen == UiScreen::Controls);
  CHECK(state.message == UiMessage::Hidden);
  controller.tick(0.2);
  CHECK(state.message == UiMessage::None);
  CHECK(state.screen == UiScreen::Controls);
  controller.tick(5.0);
  CHECK(state.screen == UiScreen::None);

  // Too late: Z does nothing any more.
  controller.handle_key(Key::Z);
  CHECK(rig.library().hidden_count() == 1U);
  CHECK(rig.current_id() != hidden);
}

TEST_CASE("Undo goes back to the hidden visual after more changes, and outlives the controls",
          "[desktop][messages]") {
  Rig rig;
  Controller& controller = rig.controller;
  const ui::UiState& state = controller.state();
  controller.handle_key(Key::Space);
  const std::string hidden = rig.current_id();
  controller.handle_key(Key::B);
  controller.handle_key(Key::N);
  controller.handle_key(Key::N);
  controller.handle_key(Key::V); // A like does not take Undo away.
  CHECK(state.message == UiMessage::Hidden);
  CHECK(state.heart);

  controller.handle_key(Key::Escape);
  CHECK(state.screen == UiScreen::None);
  controller.tick(5.5);
  REQUIRE(state.message == UiMessage::Hidden);
  REQUIRE(state.has_content());

  // Its button works without the controls and does not bring them back.
  click(controller, "undo");
  CHECK(rig.current_id() == hidden);
  CHECK(rig.library().hidden_count() == 0U);
  CHECK(state.message == UiMessage::None);
  CHECK(state.screen == UiScreen::None);

  // Hiding two in a row: Undo brings back the last one.
  controller.handle_key(Key::B);
  controller.tick(4.0);
  const std::string second = rig.current_id();
  controller.handle_key(Key::B);
  controller.tick(4.0);
  CHECK(state.message == UiMessage::Hidden);
  controller.handle_key(Key::Z);
  CHECK(rig.current_id() == second);
  CHECK(rig.library().hidden_count() == 1U);

  controller.dispatch(UiAction::UnhideAll);
  CHECK(rig.library().hidden_count() == 0U);
}

TEST_CASE("a clean screen shows no message or heart without the controls, except Undo",
          "[desktop][messages]") {
  Rig rig;
  Controller& controller = rig.controller;
  const ui::UiState& state = controller.state();
  controller.set_settings({.keep_screen_clean = true});

  controller.handle_key(Key::V);
  CHECK(rig.director().current_preset()->favorite);
  CHECK_FALSE(state.has_content());
  controller.handle_key(Key::Space); // The controls bring it up while it lasts.
  CHECK(state.message == UiMessage::Liked);
  controller.handle_key(Key::Escape);
  controller.tick(0.3); // The controls fade out.
  CHECK_FALSE(state.has_content());

  controller.tick(3.0);
  controller.handle_key(Key::B);
  CHECK(state.message == UiMessage::Hidden);
  controller.handle_key(Key::V);
  CHECK_FALSE(state.heart);
  CHECK(state.message == UiMessage::Hidden);
}

TEST_CASE("the pool and the pace apply at once and reach the settings", "[desktop][playback]") {
  std::vector<core::PresetMetadata> presets = test_presets();
  presets[0].avg_motion = 0.001F; // Calm.
  presets[1].avg_motion = 0.03F;  // Flow.
  presets[2].avg_motion = 0.03F;
  Rig rig(presets);
  Controller& controller = rig.controller;
  const ui::UiState& state = controller.state();
  open(controller, UiScreen::Mood);

  controller.dispatch(UiAction::SetPool, {.pool = core::PlaybackPool::Calm});
  CHECK(rig.current_id() == "a");
  CHECK(state.pool == core::PlaybackPool::Calm);
  CHECK(controller.settings().pool == core::PlaybackPool::Calm);
  CHECK(state.screen == UiScreen::Mood);
  CHECK(state.message == UiMessage::None);

  // Empty pools change nothing and say why.
  controller.dispatch(UiAction::SetPool, {.pool = core::PlaybackPool::Wild});
  CHECK(state.message == UiMessage::MoodPoolEmpty);
  controller.dispatch(UiAction::SetPool, {.pool = core::PlaybackPool::Liked});
  CHECK(state.message == UiMessage::LikedPoolEmpty);
  CHECK(state.pool == core::PlaybackPool::Calm);
  CHECK(controller.settings().pool == core::PlaybackPool::Calm);

  controller.dispatch(UiAction::SetPace, {.seconds = 60});
  CHECK(rig.director().auto_advance_seconds() == 60.0);
  CHECK(state.interval_seconds == 60);
  CHECK(controller.settings().auto_advance_seconds == 60);
  controller.dispatch(UiAction::SetPace, {.seconds = -1});
  CHECK(controller.settings().auto_advance_seconds == core::kMinAutoAdvanceSeconds);
}

namespace {

// test_presets() with moods, and Spectrum bars after them as both hosts have it.
std::vector<core::PresetMetadata> presets_and_bars() {
  std::vector<core::PresetMetadata> presets = test_presets();
  presets[0].avg_motion = 0.5F; // Wild.
  presets[1].avg_motion = 0.5F;
  presets[2].avg_motion = 0.5F;
  for (core::PresetMetadata& preset : presets) {
    preset.flashes_per_second = 0.0F;
  }
  presets.push_back(shell::spectrum_bars_preset());
  return presets;
}

const std::string kBars(shell::kSpectrumBarsId);

const ui::VisualItem* card(const ui::UiState& state, std::string_view id) {
  const auto it = std::find_if(state.visuals.begin(), state.visuals.end(),
                               [id](const ui::VisualItem& visual) { return visual.id == id; });
  return it == state.visuals.end() ? nullptr : &*it;
}

} // namespace

TEST_CASE("Spectrum bars is a visual of the library like any other", "[desktop][spectrum]") {
  Rig rig(presets_and_bars());
  Controller& controller = rig.controller;
  const ui::UiState& state = controller.state();
  app::Director& director = rig.director();
  REQUIRE(director.select_preset("a"));

  open(controller, UiScreen::Library);
  REQUIRE(state.visuals.size() == 4U);
  const ui::VisualItem* bars = card(state, kBars);
  REQUIRE(bars != nullptr);
  CHECK(bars == &state.visuals.back());
  CHECK(bars->title == "Spectrum bars");
  CHECK(bars->thumbnail == "thumbnails/spectrum_bars.jpg");
  CHECK_FALSE(bars->flashing);

  CHECK(controller.dispatch(UiAction::SelectPreset, {.visual_id = kBars}) == HostRequest::None);
  CHECK(state.screen == UiScreen::Controls);
  controller.tick(0.0);
  CHECK(rig.current_id() == kBars);
  CHECK(state.title == "Spectrum bars");
  CHECK(state.author.empty());
  CHECK(state.can_hide);

  // Next and Previous leave it and come back, and it counts down like the others.
  rig.run(1);
  CHECK(state.seconds_left.has_value());
  controller.handle_key(Key::N);
  const std::string next = rig.current_id();
  CHECK(next != kBars);
  controller.handle_key(Key::P);
  CHECK(rig.current_id() == kBars);

  // Stay keeps it on past the time of two changes; without Stay it ends.
  controller.handle_key(Key::L);
  const int past_two_changes = static_cast<int>(2.0 * director.auto_advance_seconds()) + 5;
  for (int second = 0; second < past_two_changes; ++second) {
    rig.run(1);
    REQUIRE(rig.current_id() == kBars);
  }
  controller.handle_key(Key::L);
  bool left = false;
  for (int second = 0; second < past_two_changes && !left; ++second) {
    rig.run(1);
    left = rig.current_id() != kBars;
  }
  CHECK(left);
}

TEST_CASE("Spectrum bars can be liked and plays in the Liked pool and its mood",
          "[desktop][spectrum]") {
  Rig rig(presets_and_bars());
  Controller& controller = rig.controller;
  const ui::UiState& state = controller.state();
  app::Director& director = rig.director();
  const core::Mood mood = core::mood_of(shell::spectrum_bars_preset());
  REQUIRE(mood != core::Mood::Wild);

  controller.dispatch(
      UiAction::SetPool,
      {.pool = mood == core::Mood::Calm ? core::PlaybackPool::Calm : core::PlaybackPool::Flow});
  CHECK(rig.current_id() == kBars); // The only visual of that mood.
  controller.dispatch(UiAction::SetPool, {.pool = core::PlaybackPool::Wild});
  CHECK(rig.current_id() != kBars);

  REQUIRE(director.select_preset(kBars));
  controller.handle_key(Key::V);
  CHECK(state.message == UiMessage::Liked);
  CHECK(state.liked);
  REQUIRE(director.select_preset("a"));
  controller.dispatch(UiAction::SetPool, {.pool = core::PlaybackPool::Liked});
  CHECK(director.pool() == core::PlaybackPool::Liked);
  CHECK(rig.current_id() == kBars);

  // It has no file to export. A liked preset has one.
  CHECK(state.liked_count == 1U);
  CHECK(state.exportable_count == 0U);
  CHECK(controller.dispatch(UiAction::ExportLiked) == HostRequest::None);
  rig.library().set_favorite("b", true);
  controller.tick(0.0);
  CHECK(state.exportable_count == 1U);
  CHECK(controller.dispatch(UiAction::ExportLiked) == HostRequest::ExportLiked);
}

TEST_CASE("hiding, Undo, and Restore all work on Spectrum bars", "[desktop][spectrum]") {
  Rig rig(presets_and_bars());
  Controller& controller = rig.controller;
  const ui::UiState& state = controller.state();
  REQUIRE(rig.director().select_preset(kBars));

  controller.handle_key(Key::B);
  CHECK(state.message == UiMessage::Hidden);
  CHECK(rig.current_id() != kBars);
  for (int change = 0; change < 20; ++change) {
    controller.handle_key(Key::N);
    REQUIRE(rig.current_id() != kBars);
  }
  controller.handle_key(Key::Z);
  CHECK(rig.current_id() == kBars);
  CHECK(rig.library().hidden_count() == 0U);

  controller.handle_key(Key::B);
  open(controller, UiScreen::Library);
  REQUIRE(card(state, kBars) != nullptr);
  CHECK(card(state, kBars)->hidden);
  controller.dispatch(UiAction::UnhideAll);
  CHECK(state.custom_message == "Restored 1 visual");
  CHECK(rig.library().hidden_count() == 0U);
  controller.handle_key(Key::Z); // Hides it again.
  CHECK(rig.library().hidden_count() == 1U);
}

TEST_CASE("Spectrum bars plays when every visual is hidden, and cannot be hidden twice",
          "[desktop][spectrum]") {
  ports::FixedClock clock(1.0);
  contract::NullVisualizerEngine engine;
  shell::BuiltinPresetRepository repository(presets_and_bars());
  app::Session session(clock, nullptr, &engine, &repository, nullptr, nullptr,
                       {.last_resort_id = kBars});
  app::Director& director = session.director();
  session.start();
  session.tick({0, 640, 360});
  Controller controller;
  controller.bind_session(&session);
  const ui::UiState& state = controller.state();
  const auto playing = [&director] {
    return director.current_preset() == nullptr ? std::string() : director.current_preset()->id;
  };

  for (int i = 0; i < 4; ++i) {
    controller.handle_key(Key::B);
  }
  REQUIRE(session.library().hidden_count() == 4U);
  CHECK(playing() == kBars);
  CHECK(state.title == "Spectrum bars");
  CHECK_FALSE(state.can_hide);

  // No more to hide: B leaves the Undo of the last one alone.
  controller.handle_key(Key::B);
  CHECK(state.message == UiMessage::Hidden);
  CHECK(playing() == kBars);
  controller.handle_key(Key::Z);
  CHECK(session.library().hidden_count() == 3U);

  // Liking it while it is hidden brings it back for good.
  controller.handle_key(Key::B);
  REQUIRE(playing() == kBars);
  REQUIRE(session.library().hidden_count() == 4U);
  controller.handle_key(Key::V);
  CHECK(state.liked);
  CHECK(session.library().hidden_count() == 3U);
  CHECK(state.can_hide);

  // So does the double tap when it is liked already.
  controller.handle_key(Key::B);
  REQUIRE(playing() == kBars);
  REQUIRE(session.library().hidden_count() == 4U);
  controller.dispatch(UiAction::LikeOnly);
  CHECK(state.liked);
  CHECK(session.library().hidden_count() == 3U);
}

TEST_CASE("settings with the old Spectrum style open on Spectrum bars once",
          "[desktop][spectrum][settings]") {
  Rig rig(presets_and_bars());
  Controller controller;
  core::UserSettings settings;
  settings.open_on_spectrum_bars = true;
  controller.set_settings(settings);
  controller.bind_session(&rig.session);
  CHECK(rig.current_id() == kBars);
  CHECK(rig.director().is_locked()); // It stayed on before too.
  CHECK_FALSE(controller.settings().open_on_spectrum_bars);

  // A normal visual from here on: Next leaves it, and binding again does not bring it back.
  controller.handle_key(Key::N);
  const std::string next = rig.current_id();
  CHECK(next != kBars);
  controller.bind_session(nullptr);
  CHECK(controller.state().visuals.empty());
  CHECK(controller.dispatch(UiAction::SelectPreset, {.visual_id = "a"}) == HostRequest::None);
  controller.bind_session(&rig.session);
  CHECK(rig.current_id() == next);
}

TEST_CASE("Export liked explains itself while Restore all can be undone",
          "[desktop][settings][messages]") {
  Rig rig(presets_and_bars());
  Controller& controller = rig.controller;
  controller.handle_key(Key::B);
  open(controller, UiScreen::Settings);
  controller.dispatch(UiAction::UnhideAll);
  REQUIRE(controller.state().message == UiMessage::Restored);

  // The reason is in the row all along. A press cannot fail silently, for there is no button.
  const ui::LayoutResult layout = controller.layout();
  const auto label = [&layout](std::string_view id) {
    const auto it = std::find_if(layout.widgets.begin(), layout.widgets.end(),
                                 [id](const ui::WidgetBox& box) { return box.id == id; });
    return it == layout.widgets.end() ? std::string("(none)") : it->label;
  };
  CHECK(label("settings_export_liked_subtitle") == "Nothing liked yet");
  CHECK(label("settings_export_liked") == "(none)");
  CHECK(controller.dispatch(UiAction::ExportLiked) == HostRequest::None);
  CHECK(controller.state().message == UiMessage::Restored); // The Undo stays.
}

TEST_CASE("the library lists the playable visuals in stable catalog order", "[desktop][library]") {
  std::vector<core::PresetMetadata> presets = test_presets();
  presets[1].author = "Someone";
  presets[1].thumbnail = "thumbs/b.webp";
  presets[1].avg_motion = 0.5F;
  Rig rig(presets);
  Controller& controller = rig.controller;
  const ui::UiState& state = controller.state();
  controller.handle_key(Key::H);
  CHECK(state.visuals.empty()); // Not read before the library opens.

  controller.handle_key(Key::D);
  REQUIRE(state.visuals.size() == 3U);
  // Note: test_presets() have no flashes_per_second, so core::is_flashing() is true.
  CHECK(state.visuals[0].title == "ALPHA");
  CHECK(state.visuals[0].mood == core::Mood::Flow);
  CHECK(state.visuals[0].flashing);
  CHECK(state.visuals[1] == ui::VisualItem{.id = "b",
                                           .title = "BRAVO",
                                           .author = "Someone",
                                           .mood = core::Mood::Wild,
                                           .flashing = true,
                                           .thumbnail = "thumbs/b.webp"});
  CHECK(state.visuals[2].id == "c");
  const std::uint64_t opened = controller.revision();
  controller.tick(1.0 / 60.0);
  CHECK(controller.revision() == opened);

  // Other visuals and likes update it without reordering.
  controller.handle_key(Key::N);
  CHECK(state.visual_id == rig.current_id());
  controller.handle_key(Key::V);
  const auto playing =
      std::find_if(state.visuals.begin(), state.visuals.end(),
                   [&](const ui::VisualItem& v) { return v.id == rig.current_id(); });
  REQUIRE(playing != state.visuals.end());
  CHECK(playing->liked);
  CHECK(state.visuals[0].id == "a");
  CHECK(controller.revision() > opened);

  // A hidden visual keeps its place, for the Hidden chip, and is not counted with the others.
  const std::string hidden = rig.current_id();
  controller.handle_key(Key::B);
  CHECK(state.screen == UiScreen::Controls);
  controller.handle_key(Key::D);
  REQUIRE(state.visuals.size() == 3U);
  REQUIRE(state.library_cache != nullptr);
  CHECK(state.library_cache->counts.all == 2U);
  CHECK(state.library_cache->counts.hidden == 1U);
  CHECK(state.library_cache->filtered_indices.size() == 2U);
  for (const std::size_t i : state.library_cache->filtered_indices) {
    CHECK(state.visuals[i].id != hidden);
  }
}

TEST_CASE("clicks show the controls, press buttons, and hide or close beside them", "[desktop]") {
  Rig rig;
  Controller& controller = rig.controller;
  const ui::UiState& state = controller.state();

  CHECK(controller.handle_pointer_click(640.0F, 360.0F) == HostRequest::None);
  CHECK(state.screen == UiScreen::Controls);
  const std::string first = rig.current_id();
  click(controller, "next");
  CHECK(rig.current_id() != first);
  CHECK(state.screen == UiScreen::Controls);

  // Picking a visual plays it, closes the library, and shows the controls.
  click(controller, "presets_drawer");
  REQUIRE(state.screen == UiScreen::Library);
  const std::size_t target = state.visuals[0].id == state.visual_id ? 1U : 0U;
  const std::string target_id = state.visuals[target].id;
  const std::string before = rig.current_id();
  click(controller, "library_card_" + std::to_string(target));
  CHECK(rig.current_id() == target_id);
  CHECK(rig.engine.loaded_presets().back() == target_id);
  CHECK(state.screen == UiScreen::Controls);
  controller.handle_key(Key::Left);
  CHECK(rig.current_id() == before);

  // The panel keeps the library open; the close button and the visual beside it close it.
  click(controller, "presets_drawer");
  click(controller, "library_header");
  CHECK(state.screen == UiScreen::Library);
  click(controller, "close");
  CHECK(state.screen == UiScreen::Controls);
  click(controller, "presets_drawer");
  controller.handle_pointer_click(100.0F, 360.0F);
  CHECK(state.screen == UiScreen::Controls);

  // With only the controls up, a click on the visual hides them.
  controller.handle_pointer_click(640.0F, 360.0F);
  CHECK(state.screen == UiScreen::None);

  // Above the library's drawer there is, on the drawer there is not.
  controller.set_viewport(ui::mobile_viewport());
  controller.set_input_mode(ui::InputMode::Touch);
  open(controller, UiScreen::Library);
  controller.tick(0.3);
  CHECK_FALSE(controller.visual_covered());
  const ui::Rect handle = widget_rect(controller, "drawer_handle");
  controller.handle_pointer_click(handle.x + 1.0F, handle.y + 1.0F);
  CHECK(state.screen == UiScreen::Library);
  controller.handle_pointer_click(540.0F, 300.0F);
  CHECK(state.screen == UiScreen::Controls);

  // The TV library covers everything: there is no visual to click on.
  controller.set_viewport(ui::tv_viewport());
  controller.set_input_mode(ui::InputMode::DPad);
  open(controller, UiScreen::Library);
  controller.tick(0.3);
  CHECK(controller.visual_covered());
  controller.handle_pointer_click(2.0F, 2.0F);
  CHECK(state.screen == UiScreen::Library);
}

TEST_CASE("the keyboard moves the focus with Tab and presses with Enter", "[desktop][focus]") {
  Rig rig;
  Controller& controller = rig.controller;
  const ui::UiState& state = controller.state();

  controller.handle_key(Key::Tab); // Hidden: only shows the controls.
  CHECK(state.screen == UiScreen::Controls);
  CHECK_FALSE(state.focus_visible);
  const std::string first = rig.current_id();
  controller.handle_key(Key::Enter); // Nothing has the focus yet.
  CHECK(rig.current_id() == first);

  // Tab reaches every button once and wraps.
  std::vector<std::string> order;
  do {
    controller.handle_key(Key::Tab);
    REQUIRE(state.focus_visible);
    order.push_back(state.focused_id);
  } while (order.size() < 10U && (order.size() == 1U || order.back() != order.front()));
  CHECK(order == std::vector<std::string>{"next", "more", "mood", "fullscreen", "hide", "favorite",
                                          "presets_drawer", "prev", "play_pause_lock", "next"});
  for (int i = 0; i < 8; ++i) {
    controller.handle_key(Key::Tab);
  }
  CHECK(state.focused_id == "play_pause_lock");
  controller.handle_key(Key::Enter);
  CHECK(state.locked);

  // Arrows still act on the visual.
  controller.handle_key(Key::Right);
  CHECK(rig.current_id() != first);
  CHECK(state.focused_id == "play_pause_lock");

  // A click hides the focus again.
  click(controller, "next");
  CHECK_FALSE(state.focus_visible);
}

TEST_CASE("Space presses the focused button like Enter", "[desktop][focus]") {
  Rig rig;
  Controller& controller = rig.controller;
  const ui::UiState& state = controller.state();

  controller.handle_key(Key::Space); // Hidden: only shows the controls.
  CHECK(state.screen == UiScreen::Controls);
  CHECK_FALSE(state.focus_visible);
  const std::string first = rig.current_id();
  controller.handle_key(Key::Space); // Nothing has the focus: nothing is pressed.
  CHECK(rig.current_id() == first);
  CHECK(state.screen == UiScreen::Controls);

  controller.handle_key(Key::Tab);
  REQUIRE(state.focused_id == "next");
  controller.handle_key(Key::Space);
  CHECK(rig.current_id() != first);

  // In a sheet too: Space on the focused switch flips it.
  open(controller, UiScreen::Settings);
  for (int i = 0; i < 40 && state.focused_id != "settings_skip_flashing"; ++i) {
    controller.handle_key(Key::Tab);
  }
  REQUIRE(state.focused_id == "settings_skip_flashing");
  controller.handle_key(Key::Space);
  CHECK(controller.settings().skip_flashing);
}

TEST_CASE("Space leaves the first run alone until something has the focus", "[desktop][focus]") {
  Controller controller;
  controller.show_first_run_if_needed();
  CHECK(controller.handle_key(Key::Space) == HostRequest::None);
  CHECK(controller.state().screen == UiScreen::FirstRun);
  controller.handle_key(Key::Tab);
  REQUIRE(controller.state().focus_visible);
  for (int i = 0; i < 5 && controller.state().focused_id != "allow_and_start"; ++i) {
    controller.handle_key(Key::Tab);
  }
  REQUIRE(controller.state().focused_id == "allow_and_start");
  controller.handle_key(Key::Space);
  CHECK(controller.state().screen != UiScreen::FirstRun);
}

TEST_CASE("Listening to scrolls by wheel and keeps the focused row in view", "[desktop][audio]") {
  Rig rig;
  Controller& controller = rig.controller;
  std::vector<ui::AudioDeviceOption> devices;
  for (int i = 1; i <= 15; ++i) {
    devices.push_back({.id = std::to_string(i), .label = "Output " + std::to_string(i)});
  }
  controller.set_audio_output_devices(devices);
  open(controller, UiScreen::Settings);
  REQUIRE(controller.scroll_settings(40.0F));
  open(controller, UiScreen::SoundSource);
  const auto offset = [&] { return controller.state().sound_source_scroll_offset; };
  const auto focus_in_view = [&] {
    const ui::LayoutResult layout = controller.layout();
    const ui::Rect view = layout.settings_scroll.content_rect;
    const auto it = std::find_if(layout.widgets.begin(), layout.widgets.end(),
                                 [&](const ui::WidgetBox& w) { return w.id == layout.focused_id; });
    return it != layout.widgets.end() &&
           (it->id == "close" ||
            (it->rect.y >= view.y && it->rect.y + it->rect.h <= view.y + view.h));
  };

  const std::uint64_t before = controller.revision();
  CHECK(controller.scroll_settings(100.0F));
  CHECK(offset() == 100.0F);
  CHECK(controller.revision() > before);
  CHECK_FALSE(controller.scroll_library(100.0F));
  CHECK(controller.scroll_settings(1e6F));
  CHECK_FALSE(controller.scroll_settings(10.0F)); // At the end.
  CHECK(controller.scroll_settings(-1e6F));
  CHECK(offset() == 0.0F);

  // The arrows, Tab, and a screen reader all bring the row along.
  for (int i = 0; i < 20; ++i) {
    controller.handle_key(Key::Down);
    CHECK(focus_in_view());
  }
  CHECK(controller.state().focused_id == "sound_demo_beat");
  CHECK(offset() > 0.0F);
  for (int i = 0; i < 20; ++i) {
    controller.handle_key(Key::Up);
    CHECK(focus_in_view());
  }
  for (int i = 0; i < 17; ++i) {
    controller.handle_key(Key::Tab);
    CHECK(focus_in_view());
  }
  controller.focus_widget("sound_device_1");
  CHECK(focus_in_view());

  // Picking a row leaves the list where it is.
  controller.focus_widget("sound_device_14");
  const float scrolled = offset();
  REQUIRE(scrolled > 0.0F);
  controller.press_widget("sound_device_14");
  CHECK(controller.state().output_device == "14");
  CHECK(offset() == scrolled);

  // A smaller window keeps the focused row in view too.
  controller.handle_key(Key::Down);
  const ui::Viewport full = controller.viewport();
  ui::Viewport smaller = full;
  smaller.height = 400;
  controller.set_viewport(smaller);
  CHECK(focus_in_view());
  controller.set_viewport(full);
  CHECK(focus_in_view());

  // Devices that go away take the offset and the focus along.
  controller.handle_key(Key::Down);
  REQUIRE(controller.state().focus_visible);
  devices.resize(1);
  controller.set_audio_output_devices(devices);
  CHECK(offset() == 0.0F);
  CHECK(focus_in_view());

  controller.handle_key(Key::Escape);
  CHECK(controller.state().screen == UiScreen::Settings);
  CHECK(controller.state().settings_scroll_offset == 40.0F);
}

TEST_CASE("only a host with a microphone offers it", "[desktop][audio]") {
  const auto offers = [](const Controller& controller, std::string_view id) {
    const ui::LayoutResult layout = controller.layout();
    return std::any_of(layout.widgets.begin(), layout.widgets.end(),
                       [id](const ui::WidgetBox& widget) { return widget.id == id; });
  };

  Controller without;
  open(without, UiScreen::NoSound);
  CHECK_FALSE(offers(without, "use_microphone"));
  CHECK(offers(without, "got_it"));
  open(without, UiScreen::SoundSource);
  CHECK_FALSE(offers(without, "sound_microphone"));
  CHECK(offers(without, "sound_device_0"));
  CHECK(offers(without, "sound_demo_beat"));

  Controller with;
  const std::uint64_t before = with.revision();
  with.set_microphone_supported(true);
  CHECK(with.revision() > before);
  open(with, UiScreen::NoSound);
  CHECK(offers(with, "use_microphone"));
  open(with, UiScreen::SoundSource);
  CHECK(offers(with, "sound_microphone"));
}

TEST_CASE("A host that cannot import opens no dialog", "[desktop][settings]") {
  Controller controller;
  controller.dispatch(UiAction::OpenScreen, {.screen = UiScreen::Settings});
  CHECK(controller.dispatch(UiAction::ImportVisuals) == HostRequest::ImportVisuals);

  const std::uint64_t before = controller.revision();
  controller.set_import_supported(false);
  CHECK(controller.revision() > before);
  CHECK(controller.dispatch(UiAction::ImportVisuals) == HostRequest::None);
}

TEST_CASE("Listening to marks and names the capture the host reports", "[desktop][audio]") {
  Controller controller;
  controller.set_input_mode(ui::InputMode::Touch);
  controller.set_viewport(ui::mobile_viewport());
  controller.set_microphone_supported(true);
  // The marked rows of the open list, and the Settings row's words.
  const auto marked = [&controller] {
    std::string ids;
    for (const ui::WidgetBox& widget : controller.layout().widgets) {
      if (widget.active && widget.id.starts_with("sound_")) {
        ids += widget.id;
      }
    }
    return ids;
  };
  const auto named = [&controller] {
    open(controller, UiScreen::Settings);
    for (const ui::WidgetBox& widget : controller.layout().widgets) {
      if (widget.id == "settings_listening_subtitle") {
        return widget.label;
      }
    }
    return std::string{};
  };
  const auto report = [&controller](const char* label, const char* banner = "") {
    controller.set_audio_label(label);
    controller.set_audio_banner(banner);
  };

  report("AUDIO: VISUALIZER(0)");
  CHECK(named() == "This device");
  open(controller, UiScreen::SoundSource);
  CHECK(marked() == "sound_device_0");

  // A choice is not marked until capture has switched.
  CHECK(controller.dispatch(UiAction::UseMicrophone) == HostRequest::UseMicrophone);
  CHECK(marked() == "sound_device_0");

  // Capture can change without a choice in the app: the launcher shortcut. The open list redraws.
  const std::uint64_t before = controller.revision();
  report("AUDIO: MICROPHONE", "Microphone capture active");
  CHECK(controller.revision() > before);
  CHECK(marked() == "sound_microphone");
  CHECK(named() == "Microphone");

  // The microphone failed and capture fell back.
  report("AUDIO: VISUALIZER(0)", "Visualizer API active");
  CHECK(named() == "This device (Visualizer API active)");
  open(controller, UiScreen::SoundSource);
  CHECK(marked() == "sound_device_0");

  // The demo beat is a choice of its own, whatever the capture behind it reports.
  CHECK(controller.dispatch(UiAction::StartDemoBeat) == HostRequest::StartDemoBeat);
  report("AUDIO: SYNTHETIC");
  CHECK(marked() == "sound_demo_beat");
  CHECK(named() == "Demo beat");
}

TEST_CASE("arrows walk and scroll an open library", "[desktop][focus]") {
  Rig rig(numbered_presets(35));
  Controller& controller = rig.controller;
  const ui::UiState& state = controller.state();
  const std::string playing = rig.current_id();
  controller.handle_key(Key::Down);
  REQUIRE(state.screen == UiScreen::Library);
  // Opening scrolls to the current visual; first Down activates focus visibility on it.
  controller.handle_key(Key::Down);
  REQUIRE(state.focus_visible);
  // Move up to the chips and back down to row 0.
  while (state.focused_id.rfind("library_card_", 0) == 0) {
    controller.handle_key(Key::Up);
  }
  CHECK(state.focused_id.rfind("library_chip_", 0) == 0);
  controller.handle_key(Key::Down);
  CHECK(state.focused_id == "library_card_0");
  // Move down across 2-column rows to the last card.
  for (int i = 0; i < 25; ++i) {
    controller.handle_key(Key::Down);
  }
  CHECK(state.focused_id == "library_card_34");
  CHECK(rig.current_id() == playing);
  const auto fully_visible = [&](std::string_view id) {
    const ui::Rect grid = ui::compute_layout(state, controller.viewport(), controller.input_mode())
                              .library_scroll.grid_rect;
    const ui::Rect card = widget_rect(controller, id);
    return card.y >= grid.y - 0.1F && card.y + card.h <= grid.y + grid.h + 0.1F;
  };
  CHECK(fully_visible("library_card_34"));
  for (int i = 0; i < 10; ++i) {
    controller.handle_key(Key::Up);
  }
  CHECK(state.focused_id == "library_card_14");
  CHECK(fully_visible("library_card_14"));
  controller.handle_key(Key::Enter);
  CHECK(rig.current_id() == "p14");
  CHECK(state.screen == UiScreen::Controls);

  open(controller, UiScreen::Library);
  for (int i = 0; i < 30; ++i) {
    controller.handle_key(Key::Up);
  }
  CHECK(state.focused_id == "close");
  controller.handle_key(Key::Enter);
  CHECK(state.screen == UiScreen::Controls);
}

TEST_CASE("on a remote, arrows move the focus in the controls and OK takes Undo",
          "[desktop][focus]") {
  Rig rig;
  Controller& controller = rig.controller;
  const ui::UiState& state = controller.state();
  controller.set_viewport(ui::tv_viewport());
  controller.set_input_mode(ui::InputMode::DPad);
  const std::string first = rig.current_id();

  controller.handle_key(Key::Right); // Hidden: changes the visual.
  CHECK(rig.current_id() != first);
  CHECK(state.screen == UiScreen::None);
  controller.handle_key(Key::Enter);
  CHECK(state.screen == UiScreen::Controls);
  const std::string second = rig.current_id();
  controller.handle_key(Key::Left);
  CHECK(rig.current_id() == second);
  CHECK(state.focused_id == "play_pause_lock"); // Stay is left of Next, the first focus.

  controller.dispatch(UiAction::HideVisual);
  CHECK(state.focused_id == "undo");
  controller.handle_key(Key::Enter);
  CHECK(rig.current_id() == second);
  CHECK(state.focused_id.empty());

  // Also without the controls.
  controller.handle_key(Key::Escape);
  controller.handle_key(Key::B);
  REQUIRE(state.screen == UiScreen::None);
  controller.handle_key(Key::Enter);
  CHECK(rig.current_id() == second);
  CHECK(state.screen == UiScreen::None);
}

TEST_CASE("the library scrolls within its range, opens at current, and filters without changing "
          "pool",
          "[desktop][library]") {
  std::vector<core::PresetMetadata> presets = numbered_presets(35);
  for (std::size_t i = 0; i < presets.size(); ++i) {
    presets[i].avg_motion = (i % 3U == 0U) ? 0.01F : (i % 3U == 1U) ? 0.03F : 0.08F;
  }
  presets[2].favorite = true;
  presets[5].favorite = true;
  Rig rig(presets);
  Controller& controller = rig.controller;
  const ui::UiState& state = controller.state();

  // Scrolling a closed library is a no-op.
  const std::uint64_t closed = controller.revision();
  CHECK_FALSE(controller.scroll_library(100.0F));
  CHECK(controller.revision() == closed);
  CHECK(state.library_scroll_offset == 0.0F);

  // Select a visual far down the catalog and confirm opening scrolls to it.
  REQUIRE(rig.session.director().select_preset("p30"));
  controller.handle_key(Key::D);
  REQUIRE(state.visuals.size() == 35U);
  const ui::LibraryScrollInfo opened_scroll =
      ui::compute_layout(state, controller.viewport(), ui::InputMode::Pointer).library_scroll;
  REQUIRE(opened_scroll.max_scroll > 0.0F);
  CHECK(state.library_scroll_offset > 0.0F);
  CHECK(controller.is_point_in_library(opened_scroll.panel_rect.x + 10.0F,
                                       opened_scroll.panel_rect.y + 10.0F));
  CHECK_FALSE(controller.is_point_in_library(10.0F, 360.0F));

  // Filter chips filter the grid without changing what plays next.
  REQUIRE(rig.session.director().pool() == core::PlaybackPool::Everything);
  click(controller, "library_chip_liked");
  CHECK(state.library_filter == ui::LibraryFilter::Liked);
  CHECK(rig.session.director().pool() == core::PlaybackPool::Everything);
  CHECK(state.library_scroll_offset == 0.0F);
  click(controller, "library_card_1"); // Second liked visual is p5.
  CHECK(rig.current_id() == "p5");
  CHECK(state.screen == UiScreen::Controls);

  // Reopen, reset to top, and verify clamping and shape changes.
  controller.handle_key(Key::D);
  controller.scroll_library(-opened_scroll.max_scroll);
  const std::uint64_t top = controller.revision();
  CHECK_FALSE(controller.scroll_library(-50.0F));
  CHECK_FALSE(controller.scroll_library(std::numeric_limits<float>::quiet_NaN()));
  CHECK(state.library_scroll_offset == 0.0F);
  CHECK(controller.revision() == top);

  CHECK(controller.scroll_library(420.0F));
  CHECK(state.library_scroll_offset == Catch::Approx(420.0F));
  CHECK(controller.revision() > top);

  // Changing viewport shape stays at the same visuals.
  controller.set_viewport(ui::foldable_viewport());
  const ui::LibraryScrollInfo unfolded = controller.layout().library_scroll;
  CHECK(unfolded.scroll_offset / unfolded.row_stride ==
        Catch::Approx(420.0F / opened_scroll.row_stride));
  controller.set_viewport(ui::desktop_viewport());
  CHECK(state.library_scroll_offset == Catch::Approx(420.0F));

  // Changing the visual, or waiting, keeps the order and the position.
  const std::vector<ui::VisualItem> order = state.visuals;
  controller.handle_key(Key::N);
  const std::string playing = rig.current_id();
  rig.run(40);
  CHECK(rig.current_id() == playing);
  CHECK(state.visuals == order);
  CHECK(state.library_scroll_offset == Catch::Approx(420.0F));

  // A card half under the header does not take the header's click.
  click(controller, "library_header");
  CHECK(rig.current_id() == playing);
  CHECK(state.screen == UiScreen::Library);

  CHECK(controller.scroll_library(opened_scroll.max_scroll + 1000.0F));
  CHECK(state.library_scroll_offset == Catch::Approx(opened_scroll.max_scroll));
  click(controller, "library_card_34");
  CHECK(rig.current_id() == "p34");
  CHECK(state.library_scroll_offset == 0.0F);
}

TEST_CASE("scrolling a 10,000-entry filtered library reuses its cache without rebuilding",
          "[desktop][library]") {
  std::vector<core::PresetMetadata> presets = numbered_presets(10000);
  for (std::size_t i = 0; i < presets.size(); ++i) {
    presets[i].avg_motion = (i % 4U == 0U) ? 0.01F : (i % 4U == 1U) ? 0.08F : 0.03F;
    presets[i].favorite = (i % 2U == 0U);
  }
  Rig rig(presets);
  Controller& controller = rig.controller;
  const ui::UiState& state = controller.state();

  controller.handle_key(Key::D);
  REQUIRE(state.visuals.size() == 10000U);
  REQUIRE(state.library_cache != nullptr);
  const auto all_cache = state.library_cache;
  CHECK(all_cache->counts.all == 10000U);
  CHECK(all_cache->counts.calm == 2500U);
  CHECK(all_cache->counts.liked == 5000U);

  controller.dispatch(UiAction::SetLibraryFilter, {.filter = ui::LibraryFilter::Calm});
  REQUIRE(state.library_cache != nullptr);
  REQUIRE(state.library_cache != all_cache);
  const auto calm_cache = state.library_cache;
  CHECK(calm_cache->filter == ui::LibraryFilter::Calm);
  CHECK(calm_cache->filtered_indices.size() == 2500U);

  const std::uint64_t before_scroll = controller.revision();
  REQUIRE(controller.scroll_library(5000.0F));
  CHECK(state.library_scroll_offset == Catch::Approx(5000.0F));
  CHECK(controller.revision() > before_scroll);
  CHECK(state.library_cache == calm_cache);

  const ui::LayoutResult layout =
      ui::compute_layout(state, controller.viewport(), controller.input_mode());
  CHECK(layout.library_scroll.filtered_count == 2500U);
  CHECK(layout.library_scroll.laid_out_cards < 40U);

  // Ticking without catalog changes keeps the exact cache and revision.
  const std::uint64_t after_scroll = controller.revision();
  controller.tick(1.0 / 60.0);
  CHECK(controller.revision() == after_scroll);
  CHECK(state.library_cache == calm_cache);

  // Direct catalog mutation via Director refreshes visuals and cache.
  rig.library().set_favorite("p1", true);
  controller.tick(0.0);
  CHECK(state.library_cache != calm_cache);
  CHECK(state.library_cache->counts.liked == 5001U);
  CHECK(controller.revision() > after_scroll);

  // Closing and reopening resets filter to All and refreshes the cache filter.
  controller.handle_key(Key::Escape);
  controller.handle_key(Key::D);
  CHECK(state.library_filter == ui::LibraryFilter::All);
  REQUIRE(state.library_cache != nullptr);
  CHECK(state.library_cache->filter == ui::LibraryFilter::All);
  CHECK(state.library_cache->counts.liked == 5001U);
}

TEST_CASE("Tab keeps a newly focused library chip or card scrolled into view", "[desktop][focus]") {
  Rig rig(numbered_presets(35));
  Controller& controller = rig.controller;
  const ui::UiState& state = controller.state();
  REQUIRE(rig.director().select_preset("p34"));
  controller.handle_key(Key::D);
  REQUIRE(state.library_scroll_offset > 0.0F);

  // Tabbing cycles through visible focusable widgets and keeps chips/cards in view.
  controller.set_input_mode(ui::InputMode::Touch); // With a mouse the chips wrap instead.
  controller.set_viewport(ui::narrow_phone_viewport());
  controller.dispatch(UiAction::SetLibraryFilter, {.filter = ui::LibraryFilter::All});
  controller.scroll_library_chips(1000.0F);
  REQUIRE(state.library_chip_scroll_offset > 0.0F);
  controller.handle_key(Key::Tab);
  // Keep pressing Tab until a chip receives focus and verify it is scrolled back into view.
  bool saw_chip = false;
  for (int i = 0; i < 40; ++i) {
    if (ui::library_filter_for_chip(state.focused_id).has_value()) {
      saw_chip = true;
      const ui::LayoutResult layout =
          ui::compute_layout(state, controller.viewport(), controller.input_mode());
      const ui::Rect chip = widget_rect(controller, state.focused_id);
      const ui::Rect& strip = layout.library_scroll.chips_rect;
      CHECK(chip.x >= strip.x - 0.5F);
      CHECK(chip.x + chip.w <= strip.x + strip.w + 0.5F);
      break;
    }
    controller.handle_key(Key::Tab);
  }
  CHECK(saw_chip);
}

TEST_CASE("the revision changes only with what is drawn", "[desktop]") {
  Rig rig(test_presets(), 0.25);
  Controller& controller = rig.controller;
  const ui::UiState& state = controller.state();
  const std::uint64_t start = controller.revision();
  controller.tick(1.0 / 60.0);
  controller.set_frame_stats(45.0F, 0.85F);
  CHECK(controller.revision() == start);

  controller.handle_key(Key::H);
  CHECK(controller.revision() == start + 1U);
  CHECK(state.fps == 45.0F);

  // The countdown text changes once per second; the ring in between does not count.
  REQUIRE(state.seconds_left == 20);
  std::uint64_t changes = 0;
  std::uint64_t last = controller.revision();
  float ring = state.ring_progress;
  bool ring_moves = true;
  for (int i = 0; i < 16; ++i) {
    rig.session.tick({0, 640, 360});
    controller.tick(0.25);
    ring_moves = ring_moves && state.ring_progress > ring;
    ring = state.ring_progress;
    changes += controller.revision() - last;
    last = controller.revision();
  }
  CHECK(ring_moves);
  CHECK(changes == 4U);
  CHECK(state.seconds_left == 16);

  // The library does not show the numbers of the controls.
  open(controller, UiScreen::Library);
  const std::uint64_t opened = controller.revision();
  controller.set_frame_stats(30.0F, 1.0F);
  CHECK(controller.revision() == opened);

  // Hiding counts once, and then nothing does.
  controller.handle_key(Key::H);
  CHECK(controller.revision() == opened + 1U);
  controller.tick(1.0 / 60.0);
  controller.set_frame_stats(60.0F, 0.5F);
  CHECK(controller.revision() == opened + 1U);
}

TEST_CASE("overlay layer draws only when visible and re-rasterizes on change", "[desktop]") {
  Controller controller;
  controller.set_viewport(ui::desktop_viewport());
  hosts::desktop::OverlayLayer layer;

  const auto has_content = [&layer] {
    const std::vector<std::uint8_t>& rgba = layer.image().rgba;
    return std::any_of(rgba.begin(), rgba.end(), [](std::uint8_t v) { return v != 0U; });
  };
  CHECK(layer.refresh(controller.state(), controller.layout(), controller.revision()));
  CHECK_FALSE(has_content());

  controller.handle_key(Key::H);
  CHECK(layer.refresh(controller.state(), controller.layout(), controller.revision()));
  CHECK(has_content());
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
  CHECK_FALSE(layer.refresh(controller.state(), controller.layout(), controller.revision()));

  // Same size and revision, but a new density, input mode, or text scale re-rasterizes.
  ui::Viewport dense = controller.viewport();
  dense.density_scale = 2.0F;
  const auto refresh = [&](ui::InputMode mode) {
    return layer.refresh(controller.state(), ui::compute_layout(controller.state(), dense, mode),
                         controller.revision());
  };
  CHECK(refresh(ui::InputMode::Pointer));
  CHECK_FALSE(refresh(ui::InputMode::Pointer));
  CHECK(refresh(ui::InputMode::Touch));
  CHECK_FALSE(refresh(ui::InputMode::Touch));
  dense.text_scale = 1.2F;
  CHECK(refresh(ui::InputMode::Touch));
}

TEST_CASE("the software overlay moves the ring four times per second", "[desktop]") {
  ui::UiState state;
  state.interval_seconds = 20;
  int steps = 0;
  int last = hosts::desktop::overlay_ring_step(state);
  for (int frame = 1; frame <= 600; ++frame) { // Ten seconds at 60 FPS.
    state.ring_progress = static_cast<float>(frame) / 1200.0F;
    const int step = hosts::desktop::overlay_ring_step(state);
    steps += step != last ? 1 : 0;
    last = step;
  }
  CHECK(steps == 40);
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
  Controller& controller = rig.controller;
  const ui::Viewport fold{"android", 1968, 2184, 2.625F, false};
  controller.set_viewport(fold);
  controller.set_input_mode(ui::InputMode::Touch);
  controller.handle_key(Key::H);
  REQUIRE(controller.state().overlay_visible());

  hosts::desktop::OverlayLayer layer;
  REQUIRE(layer.refresh(controller.state(), controller.layout(), controller.revision()));
  const ui::RgbaImage& small = layer.image();
  REQUIRE(small.width == 923U);
  REQUIRE(small.height == 1024U);
  CHECK_FALSE(layer.refresh(controller.state(), controller.layout(), controller.revision()));

  // The reference: the same overlay at full resolution.
  ui::RgbaImage full = ui::make_solid_image(fold.width, fold.height, {0, 0, 0, 0});
  ui::SoftwareOverlayRenderer(full).render_overlay(controller.state(), controller.layout());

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

TEST_CASE("frame stats only bump the revision when the printed readout changes", "[desktop]") {
  Rig rig;
  Controller& controller = rig.controller;
  controller.set_settings({.show_performance = true});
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

constexpr ui::Surface kControlsPanel = ui::panel_surface(UiScreen::Controls);

TEST_CASE("every screen slides in and out over 220 ms, at once with reduced motion",
          "[desktop][motion]") {
  const bool reduced = GENERATE(false, true);
  const UiScreen screen = GENERATE(UiScreen::Controls, UiScreen::Library, UiScreen::Mood,
                                   UiScreen::Settings, UiScreen::SoundSource);
  INFO("reduced=" << reduced << " screen=" << static_cast<int>(screen));
  Rig rig;
  Controller& controller = rig.controller;
  const ui::UiState& state = controller.state();
  const float& reveal = state.reveals[ui::panel_surface(screen)];
  ui::Viewport viewport = ui::mobile_viewport();
  viewport.reduced_motion = reduced;
  controller.set_viewport(viewport);
  if (screen != UiScreen::Controls) {
    controller.handle_key(Key::H);
    controller.tick(1.0);
  }

  open(controller, screen);
  CHECK((reveal == 1.0F) == reduced);
  CHECK(reveal > 0.0F); // The first frame already draws something.
  CHECK(state.has_leaving() == (!reduced && screen != UiScreen::Controls));
  controller.tick(0.05);
  CHECK((reveal < 1.0F) == !reduced);
  const std::uint64_t revision = controller.revision();
  const float early = reveal;
  controller.tick(0.05);
  CHECK((reveal > early) == !reduced);
  CHECK(controller.revision() == revision); // Renderers move it without a new layout.
  controller.tick(0.12);
  CHECK(reveal == 1.0F);
  CHECK_FALSE(state.has_leaving());

  controller.handle_key(Key::Escape);
  CHECK(state.screen != screen);
  CHECK((state.leaving[ui::panel_surface(screen)] != nullptr) == !reduced);
  CHECK(state.has_content() == (!reduced || screen != UiScreen::Controls));
  controller.tick(0.05);
  CHECK((reveal > 0.0F) == !reduced);
  // Only the destination has widgets.
  ui::UiState rest = state;
  rest.leaving = {};
  CHECK(controller.layout().widgets.size() ==
        ui::compute_layout(rest, viewport, controller.input_mode()).widgets.size());
  controller.tick(0.17);
  CHECK(reveal == 0.0F);
  CHECK_FALSE(state.has_leaving());
  CHECK(state.has_content() == (screen != UiScreen::Controls));
}

TEST_CASE("surfaces ease out on the way out too, and turning back never jumps",
          "[desktop][motion]") {
  Rig rig;
  Controller& controller = rig.controller;
  const ui::UiState& state = controller.state();
  const float& controls = state.reveals[kControlsPanel];
  const float& library = state.reveals[ui::panel_surface(UiScreen::Library)];
  controller.handle_key(Key::H);
  controller.tick(1.0);

  controller.handle_key(Key::Escape);
  CHECK(controls == 1.0F);
  controller.tick(0.055);
  const float first = controls;
  controller.tick(0.055);
  const float second = controls;
  CHECK(1.0F - first > first - second); // Fast at first, then slower.

  controller.handle_key(Key::H);
  CHECK(controls == second);
  CHECK_FALSE(state.has_leaving());
  controller.tick(0.055);
  CHECK(controls > second);

  // The library turns back too, and the controls with it.
  controller.tick(1.0);
  controller.handle_key(Key::D);
  controller.tick(0.055);
  const float in = library;
  const float out = controls;
  CHECK(in > 0.0F);
  CHECK(in + out == Catch::Approx(1.0F)); // No moment without either.
  controller.handle_key(Key::Escape);
  CHECK(library == in);
  CHECK(controls == out);
  CHECK(state.leaving[ui::panel_surface(UiScreen::Library)] != nullptr);
  CHECK(state.leaving[kControlsPanel] == nullptr);
  controller.tick(0.02);
  CHECK(library < in);
  CHECK(controls > out);

  // Hiding everything meanwhile lets both go on from where they are.
  const float library_now = library;
  const float controls_now = controls;
  controller.handle_key(Key::Escape);
  CHECK(library == library_now);
  CHECK(controls == controls_now);
  CHECK(state.has_leaving());
  controller.tick(0.3);
  CHECK_FALSE(state.has_content());
}

TEST_CASE("a new screen takes input, focus and the visual's cover from its first frame",
          "[desktop][motion]") {
  Rig rig;
  Controller& controller = rig.controller;
  const ui::UiState& state = controller.state();
  controller.set_viewport(ui::mobile_viewport());
  controller.set_input_mode(ui::InputMode::Touch);
  controller.handle_key(Key::H);
  controller.tick(1.0);
  const ui::Rect next = widget_rect(controller, "next");
  const std::string playing = rig.current_id();

  click(controller, "presets_drawer");
  REQUIRE(state.screen == UiScreen::Library);
  controller.tick(0.01);
  CHECK_FALSE(controller.is_point_on_visual(next.x + 1.0F, next.y + 1.0F));
  CHECK(controller.layout().focused_id != "next");
  controller.handle_pointer_click(next.x + next.w / 2.0F, next.y + next.h / 2.0F);
  CHECK(rig.current_id() == playing); // Nothing on the leaving controls reacts.
  REQUIRE(state.screen == UiScreen::Library);
  click(controller, "close");
  CHECK(state.screen == UiScreen::Controls);
  controller.tick(0.01);
  click(controller, "next");
  CHECK(rig.current_id() != playing);

  open(controller, UiScreen::Settings);
  controller.tick(0.01);
  controller.tick(0.3);
  CHECK_FALSE(controller.visual_covered()); // The visual goes on above every drawer.

  // The TV library covers it once it is in, and no longer from the first frame of the way out.
  controller.set_viewport(ui::tv_viewport());
  controller.set_input_mode(ui::InputMode::DPad);
  open(controller, UiScreen::Library);
  controller.tick(0.01);
  CHECK_FALSE(controller.visual_covered());
  controller.tick(0.3);
  CHECK(controller.visual_covered());
  controller.handle_key(Key::Escape);
  CHECK_FALSE(controller.visual_covered());
}

TEST_CASE("a pull on the touch controls hides them or lets them back up", "[android][motion]") {
  Rig rig;
  Controller& controller = rig.controller;
  controller.set_viewport(ui::mobile_viewport());
  controller.set_input_mode(ui::InputMode::Touch);
  controller.dispatch(UiAction::ShowOverlay);
  controller.tick(0.3);
  const ui::Rect panel = controller.layout().drawer_rect;
  REQUIRE(controller.can_pull_drawer(panel.x + 1.0F, panel.y + 1.0F));
  CHECK_FALSE(controller.can_pull_drawer(panel.x + 1.0F, panel.y - 1.0F));

  controller.grab_drawer();
  controller.pull_drawer(100.0F);
  controller.release_drawer(false);
  controller.tick(0.3);
  CHECK(controller.state().screen == UiScreen::Controls);
  CHECK_FALSE(controller.state().controls_pulled);

  controller.grab_drawer();
  controller.pull_drawer(100.0F);
  controller.release_drawer(true);
  CHECK(controller.state().screen == UiScreen::None);
}

TEST_CASE("one drawer takes the place of another at the same upper edge", "[desktop][motion]") {
  Rig rig;
  Controller& controller = rig.controller;
  const ui::UiState& state = controller.state();
  controller.set_viewport(ui::mobile_viewport());
  controller.set_input_mode(ui::InputMode::Touch);
  const auto edge = [&] { // Of the open drawer, as it is drawn.
    const ui::LayoutResult layout = controller.layout();
    return layout.drawer_rect.y +
           ui::reveal_of(layout.panel, state.reveals, layout.draw_list).offset;
  };
  const auto fades = [&](UiScreen screen) { // On top of the open drawer, without a slide.
    const ui::Surface surface = ui::panel_surface(screen);
    const ui::DrawList list = controller.layout().draw_list;
    return state.leaving[surface] != nullptr && list.drawers[surface] == 0.0F &&
           ui::surface_of(list.commands.back()) == surface;
  };
  open(controller, UiScreen::Settings);
  controller.tick(0.3);
  const float tall = edge();
  CHECK(tall == 600.0F);

  // Same height: the drawer stays, and what is in it changes.
  open(controller, UiScreen::About);
  CHECK(edge() == tall);
  CHECK(fades(UiScreen::Settings));
  controller.tick(0.05);
  CHECK(edge() == tall);
  ui::RgbaImage midway = ui::make_solid_image(1080, 2400, {0, 0, 0, 0});
  ui::rasterize_draw_list(midway, controller.layout().draw_list, 1.0F, 1.0F,
                          {.animation = ui::animation_values(state)});
  bool opaque = true; // Below the round corners, no visual shines through.
  for (std::size_t i = (std::size_t{700} * 1080U) * 4U + 3U; i < midway.rgba.size(); i += 4U) {
    opaque = opaque && midway.rgba[i] == 255U;
  }
  CHECK(opaque);
  for (std::size_t i = 3U; i < (std::size_t{600} * 1080U) * 4U; i += 4U) {
    opaque = opaque && midway.rgba[i] == 0U; // And nothing is above the edge.
  }
  CHECK(opaque);
  controller.handle_key(Key::Escape); // Back at once, midway.
  CHECK(state.screen == UiScreen::Settings);
  CHECK(edge() == tall);
  CHECK(fades(UiScreen::About));
  controller.tick(0.3);
  CHECK_FALSE(state.has_leaving());

  // To a lower one: it is there at once, below the fading tall one. Back up it grows from there.
  open(controller, UiScreen::Mood);
  const float low = edge();
  CHECK(low > tall);
  CHECK(fades(UiScreen::Settings));
  controller.tick(0.3);
  controller.handle_key(Key::Escape);
  CHECK(edge() == Catch::Approx(low).margin(1.0F));
  controller.tick(0.05);
  CHECK(edge() < low);
  CHECK(edge() > tall);
  controller.tick(0.3);
  CHECK(edge() == tall);

  // Pulled halfway down and let go, About gives way to Settings from where it is.
  open(controller, UiScreen::About);
  controller.tick(0.3);
  controller.grab_drawer();
  controller.pull_drawer(900.0F);
  CHECK(edge() == 1500.0F);
  controller.release_drawer(true);
  CHECK(state.screen == UiScreen::Settings);
  CHECK(edge() == Catch::Approx(1500.0F).margin(1.0F));
  CHECK(fades(UiScreen::About));
  controller.tick(0.3);
  CHECK(edge() == tall);

  // Closed midway: only the open drawer slides down.
  open(controller, UiScreen::About);
  controller.tick(0.05);
  controller.handle_key(Key::Escape);
  controller.tick(0.05);
  controller.handle_key(Key::Escape);
  CHECK(state.screen == UiScreen::Controls);
  CHECK(state.leaving[ui::panel_surface(UiScreen::About)] == nullptr);
  CHECK(controller.layout().draw_list.drawers[ui::panel_surface(UiScreen::Settings)] == 1800.0F);

  // Another one opened while it still slides starts at its edge.
  controller.tick(0.02);
  const ui::DrawList sliding = controller.layout().draw_list;
  const float left =
      600.0F + ui::reveal_of(ui::panel_surface(UiScreen::Settings), state.reveals, sliding).offset;
  REQUIRE(left > tall);
  open(controller, UiScreen::Library);
  CHECK(edge() == Catch::Approx(left).margin(1.0F));

  // Without motion the next one is just there.
  ui::Viewport still = ui::mobile_viewport();
  still.reduced_motion = true;
  controller.set_viewport(still);
  open(controller, UiScreen::Settings);
  CHECK(edge() == tall);
  CHECK_FALSE(state.has_leaving());
}

TEST_CASE("unfolding keeps the visuals in view although the columns change", "[desktop][library]") {
  Rig rig(numbered_presets(200));
  Controller& controller = rig.controller;
  controller.set_viewport(ui::mobile_viewport());
  controller.set_input_mode(ui::InputMode::Touch);
  open(controller, UiScreen::Library);
  controller.scroll_library(-100000.0F);
  const float stride = controller.layout().library_scroll.row_stride;
  controller.scroll_library(30.0F * stride); // Visual 60 is the first.
  controller.set_viewport(ui::foldable_viewport());
  const ui::LibraryScrollInfo open_scroll = controller.layout().library_scroll;
  REQUIRE(open_scroll.columns == 3U);
  CHECK(open_scroll.scroll_offset == Catch::Approx(20.0F * open_scroll.row_stride).margin(1.0F));
  controller.set_viewport(ui::landscape_phone_viewport());
  controller.set_viewport(ui::mobile_viewport());
  CHECK(controller.layout().library_scroll.scroll_offset ==
        Catch::Approx(30.0F * stride).margin(1.0F));
}

TEST_CASE("the visual goes on behind the library's drawer, which Back slides down",
          "[desktop][motion][library]") {
  Rig rig(numbered_presets(40));
  Controller& controller = rig.controller;
  const ui::UiState& state = controller.state();
  const ui::Surface drawer = ui::panel_surface(UiScreen::Library);
  controller.set_viewport(ui::mobile_viewport());
  controller.set_input_mode(ui::InputMode::Touch);
  open(controller, UiScreen::Library);
  for (int i = 0; i < 40; ++i) { // On its way and at rest.
    CHECK_FALSE(controller.visual_covered());
    controller.tick(0.016);
  }
  CHECK(state.reveals[drawer] == 1.0F);

  // Turning the phone and back keeps the place in the list.
  controller.scroll_library(-100000.0F);
  controller.scroll_library(900.0F);
  controller.set_viewport(ui::landscape_phone_viewport());
  CHECK(state.screen == UiScreen::Library);
  controller.set_viewport(ui::mobile_viewport());
  CHECK(state.library_scroll_offset == Catch::Approx(900.0F).margin(0.5F));

  controller.handle_key(Key::Escape);
  CHECK(state.screen == UiScreen::Controls);
  CHECK(state.leaving[drawer] != nullptr);
  controller.tick(0.05);
  const ui::DrawList list = controller.layout().draw_list;
  const ui::Reveal reveal = ui::reveal_of(drawer, state.reveals, list);
  CHECK(reveal.opacity == 1.0F);
  CHECK(reveal.offset > 0.0F);
  CHECK(reveal.offset < 1800.0F);
  controller.tick(0.2);
  CHECK(state.leaving[drawer] == nullptr);
}

TEST_CASE("the first-run warning covers the visual at once", "[desktop][motion]") {
  Controller controller;
  controller.show_first_run_if_needed();
  REQUIRE(controller.state().screen == UiScreen::FirstRun);
  CHECK(controller.state().reveals[ui::panel_surface(UiScreen::FirstRun)] == 1.0F);
  CHECK(controller.visual_covered());
  controller.dispatch(UiAction::AcceptFirstRun);
  CHECK(controller.state().has_leaving());
}

TEST_CASE("messages fade in and out where they are", "[desktop][motion]") {
  const bool reduced = GENERATE(false, true);
  INFO("reduced=" << reduced);
  Rig rig;
  Controller& controller = rig.controller;
  const ui::UiState& state = controller.state();
  ui::Viewport viewport = ui::desktop_viewport();
  viewport.reduced_motion = reduced;
  controller.set_viewport(viewport);
  const ui::Surface surface = ui::message_surface(UiScreen::None);
  const float& reveal = state.reveals[surface];

  controller.handle_key(Key::B);
  REQUIRE(state.message == UiMessage::Hidden);
  controller.tick(0.05);
  CHECK((reveal < 1.0F) == !reduced);
  controller.tick(0.2);
  CHECK(reveal == 1.0F);

  // Undo works at once and only then fades, without its button.
  const ui::Rect undo = widget_rect(controller, "undo");
  click(controller, "undo");
  CHECK(state.message == UiMessage::None);
  CHECK(state.has_content() == !reduced);
  CHECK(controller.layout().widgets.empty());
  CHECK((state.leaving[surface] != nullptr) == !reduced);
  controller.tick(0.05);
  const float faded = reveal;
  CHECK((faded > 0.0F) == !reduced);
  CHECK(faded < 1.0F);

  // The next one goes on from there, with its own words.
  controller.handle_key(Key::B);
  CHECK(reveal >= faded);
  CHECK(state.leaving[surface] == nullptr);
  CHECK(widget_rect(controller, "undo").y == undo.y);

  // The controls bring it along: it fades here and comes in above them.
  controller.tick(0.3);
  controller.handle_key(Key::H);
  controller.tick(0.05);
  CHECK((state.leaving[surface] != nullptr) == !reduced);
  CHECK((state.reveals[ui::message_surface(UiScreen::Controls)] < 1.0F) == !reduced);
  CHECK(widget_rect(controller, "undo").y < undo.y);
  controller.tick(0.3);
  CHECK_FALSE(state.has_leaving());
}

TEST_CASE("reopening Settings keeps one copy of the fading message", "[desktop][motion]") {
  Rig rig;
  Controller& controller = rig.controller;
  controller.set_viewport(ui::mobile_viewport());
  controller.set_input_mode(ui::InputMode::Touch);
  open(controller, UiScreen::Settings);
  controller.tick(0.3);
  controller.show_status_message("Added 2 visuals");
  controller.tick(0.3);

  controller.handle_key(Key::Escape);
  controller.tick(0.05);
  const auto surface = ui::message_surface(UiScreen::Settings);
  const auto outgoing = controller.state().leaving[surface];
  REQUIRE(outgoing);
  REQUIRE(controller.state().reveals[surface] > 0.0F);

  open(controller, UiScreen::Settings);
  REQUIRE(controller.state().leaving[surface]);
  CHECK(*controller.state().leaving[surface] == *outgoing);
}

TEST_CASE("a new window size or reduced motion ends every motion", "[desktop][motion]") {
  Rig rig;
  Controller& controller = rig.controller;
  const ui::UiState& state = controller.state();
  controller.handle_key(Key::H);
  ui::Viewport viewport = controller.viewport();
  UiScreen screen = UiScreen::Settings;
  SECTION("size") {
    viewport.width += 100;
  }
  SECTION("reduced motion") {
    viewport.reduced_motion = true;
  }
  SECTION("size, on the first way in") {
    viewport.width += 100;
    screen = UiScreen::Controls;
  }
  SECTION("reduced motion, on the first way in") {
    viewport.reduced_motion = true;
    screen = UiScreen::Controls;
  }
  if (screen != UiScreen::Controls) {
    controller.tick(1.0);
    open(controller, screen);
  }
  controller.tick(0.05);
  REQUIRE(state.reveals[ui::panel_surface(screen)] < 1.0F);
  controller.set_viewport(viewport);
  // At once: the desktop loop draws before the next tick.
  CHECK_FALSE(state.has_leaving());
  CHECK(state.reveals[ui::panel_surface(screen)] == 1.0F);
  if (screen != UiScreen::Controls) {
    CHECK(state.reveals[kControlsPanel] == 0.0F);
  }
}

TEST_CASE("a message that the clean screen drops leaves nothing behind there",
          "[desktop][motion]") {
  Rig rig;
  Controller& controller = rig.controller;
  const ui::UiState& state = controller.state();
  controller.set_settings({.keep_screen_clean = true});
  controller.handle_key(Key::H);
  controller.tick(4.9);
  controller.show_status_message("Added 2 visuals");
  controller.tick(0.05);
  REQUIRE(state.message == UiMessage::Custom);
  REQUIRE(state.screen == UiScreen::Controls);
  controller.tick(0.1); // The controls hide on their own.
  REQUIRE(state.screen == UiScreen::None);
  CHECK(state.message == UiMessage::None);
  CHECK(state.leaving[ui::message_surface(UiScreen::Controls)] != nullptr);
  CHECK(state.leaving[ui::message_surface(UiScreen::None)] == nullptr);
  CHECK(state.reveals[ui::message_surface(UiScreen::None)] == 0.0F);
}

TEST_CASE("a tap on a leaving panel brings the controls back instead of pressing it",
          "[desktop][motion]") {
  Rig rig;
  Controller& controller = rig.controller;
  controller.handle_key(Key::H);
  controller.tick(1.0);
  const ui::Rect next = widget_rect(controller, "next");
  controller.handle_key(Key::Escape);
  controller.tick(0.05);
  const std::string playing = rig.current_id();
  controller.handle_pointer_click(next.x + next.w / 2.0F, next.y + next.h / 2.0F);
  CHECK(controller.state().screen == UiScreen::Controls);
  CHECK(rig.current_id() == playing);
}

TEST_CASE("a click on a gap in the bar is not a click on the visual", "[desktop]") {
  Rig rig;
  Controller& controller = rig.controller;
  controller.handle_key(Key::H);
  const ui::Rect bar = widget_rect(controller, "transport_dock");
  const ui::Rect like = widget_rect(controller, "favorite");
  const ui::Rect prev = widget_rect(controller, "prev");
  const ui::Rect library = widget_rect(controller, "presets_drawer");
  const ui::Rect title = widget_rect(controller, "preset_title");
  const float middle = bar.y + bar.h / 2.0F;
  for (const auto& [x, y] : {std::pair{(like.x + like.w + library.x) / 2.0F, middle},
                             std::pair{title.x + title.w / 2.0F, title.y + title.h / 2.0F},
                             std::pair{prev.x + prev.w / 2.0F, bar.y + 2.0F}}) {
    INFO(x << ", " << y);
    CHECK_FALSE(controller.is_point_on_visual(x, y));
    controller.handle_pointer_click(x, y);
    CHECK(controller.state().screen == UiScreen::Controls);
  }
  CHECK(controller.is_point_on_visual(prev.x, bar.y - 2.0F));
  controller.handle_pointer_click(prev.x, bar.y - 2.0F);
  CHECK(controller.state().screen == UiScreen::None);
}

TEST_CASE("a resting pointer hovers a button and gets its tooltip after half a second",
          "[desktop][tooltip]") {
  Rig rig;
  Controller& controller = rig.controller;
  const ui::UiState& state = controller.state();
  controller.handle_key(Key::H);
  controller.tick(1.0);
  const ui::Rect next = widget_rect(controller, "next");
  const float x = next.x + next.w / 2.0F;
  const float y = next.y + next.h / 2.0F;

  controller.handle_pointer_motion(x, y);
  CHECK(state.hovered_id == "next");
  CHECK_FALSE(state.tooltip);
  controller.tick(0.4);
  CHECK_FALSE(state.tooltip);
  const std::uint64_t revision = controller.revision();
  controller.tick(0.2);
  CHECK(state.tooltip);
  CHECK(controller.revision() > revision);
  const ui::LayoutResult shown =
      ui::compute_layout(state, controller.viewport(), controller.input_mode());
  CHECK(std::any_of(shown.widgets.begin(), shown.widgets.end(),
                    [](const ui::WidgetBox& w) { return w.label == "Next visual (Right)"; }));

  // Another button starts its own half second, and the visual has no tooltip.
  const ui::Rect more = widget_rect(controller, "more");
  controller.handle_pointer_motion(more.x + more.w / 2.0F, more.y + more.h / 2.0F);
  CHECK(state.hovered_id == "more");
  CHECK_FALSE(state.tooltip);
  controller.handle_pointer_motion(640.0F, 100.0F);
  CHECK(state.hovered_id.empty());
  controller.handle_pointer_motion(x, y);
  controller.handle_key(Key::Escape);
  CHECK(state.hovered_id.empty());
}

TEST_CASE("leaving a button that went away with its message clears the hover",
          "[desktop][tooltip]") {
  Rig rig;
  Controller& controller = rig.controller;
  controller.handle_key(Key::B);
  const ui::Rect undo = widget_rect(controller, "undo");
  controller.handle_pointer_motion(undo.x + undo.w / 2.0F, undo.y + undo.h / 2.0F);
  REQUIRE(controller.state().hovered_id == "undo");
  controller.tick(10.0);
  controller.tick(0.3); // The message has faded.
  REQUIRE_FALSE(controller.state().has_content());

  controller.handle_pointer_motion(5.0F, 5.0F);
  controller.handle_key(Key::B);
  CHECK(controller.state().hovered_id.empty());
  CHECK_FALSE(controller.state().tooltip);
}

TEST_CASE("the buttons of the controls open their sheets", "[desktop]") {
  Rig rig;
  Controller& controller = rig.controller;
  const ui::UiState& state = controller.state();
  for (const auto& [id, screen] :
       {std::pair{"mood", UiScreen::Mood}, std::pair{"more", UiScreen::Settings},
        std::pair{"presets_drawer", UiScreen::Library}}) {
    INFO(id);
    controller.handle_key(Key::H);
    click(controller, id);
    CHECK(state.screen == screen);
    click(controller, "close");
    CHECK(state.screen == UiScreen::Controls);
    controller.handle_key(Key::Escape);
    controller.tick(0.5);
  }
  controller.handle_key(Key::H);
  CHECK(click(controller, "fullscreen") == HostRequest::ApplyFullscreen);
  CHECK_FALSE(state.fullscreen);
}

TEST_CASE("frame cost is the larger of tick CPU time and the newest GPU time", "[desktop]") {
  shell::FrameCostTracker cost;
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
  shell::GpuQueryRing ring(2);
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
  shell::GpuQueryRing ring(kSlots);
  shell::FrameCostTracker cost;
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

TEST_CASE("Late GPU results from a crossfade cannot lower the solo visual's scale",
          "[app][governor][crossfade]") {
  constexpr std::size_t kSlots = 4;
  shell::GpuQueryRing ring(kSlots);
  shell::FrameCostTracker cost;
  std::array<double, kSlots> results{};
  core::FixedStepClock clock;
  core::PresetCatalog catalog;
  catalog.add({"a", "A", "a.milk"});
  catalog.add({"b", "B", "b.milk"});
  contract::NullVisualizerEngine engine;
  app::Director director(catalog, nullptr, &engine);
  const ports::RenderTarget target{0U, 640U, 360U};

  REQUIRE(director.select_preset("a"));
  director.step(clock.advance(), target);
  REQUIRE(director.select_preset("b"));
  const double end = clock.current().seconds + engine.last_transition_seconds();
  double frame_cost_ms = 0.0;
  while (clock.current().seconds < end + 0.75) {
    const auto time = clock.advance();
    if (time.frame_index > kSlots) {
      const auto slot = ring.next_to_collect();
      REQUIRE(slot);
      if (ring.collect()) {
        cost.add_gpu_sample(results[*slot]);
      }
    }
    const auto slot = ring.begin();
    REQUIRE(slot);
    const auto before = director.latest_resolution();
    const auto after = director.step(time, target, frame_cost_ms).resolution;
    REQUIRE(after.scale == 1.0F);
    results[*slot] = time.seconds < end ? 18.0 : 4.0;
    ring.end();
    frame_cost_ms = cost.cost_ms(2.0);
    if (before.scale != after.scale || director.frame_cost_invalidated()) {
      ring.discard_in_flight();
      cost.reset();
      frame_cost_ms = 0.0;
    }
  }
  CHECK(frame_cost_ms == 4.0);
  CHECK(director.latest_resolution().p95_ms == 4.0F);
}

TEST_CASE("SteadyClock clamps stalls to one 0.25s step with no catch-up burst", "[desktop]") {
  using namespace std::chrono;
  const steady_clock::time_point t0 = steady_clock::now();
  shell::SteadyClock clock(t0);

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

TEST_CASE("desktop CLI screensaver modes", "[desktop][cli]") {
  const auto defaults = parse({});
  REQUIRE(defaults.options);
  CHECK_FALSE(defaults.options->screensaver);
  CHECK_FALSE(defaults.options->screensaver_preview);

  for (const std::string_view arg : {"--screensaver", "/s", "/S", "-s"}) {
    INFO("arg: " << arg);
    const auto saver = parse({"--windowed", arg});
    REQUIRE(saver.options);
    CHECK(saver.options->screensaver);
    CHECK(saver.options->fullscreen);
  }
  for (const auto& args :
       {std::vector<std::string_view>{"/p", "1234"}, std::vector<std::string_view>{"/P:1234"}}) {
    const hosts::desktop::CliParseResult preview = hosts::desktop::parse_cli(args);
    REQUIRE(preview.options);
    CHECK(preview.options->screensaver_preview);
    CHECK_FALSE(preview.options->screensaver);
  }
  for (const std::string_view arg : {"/c", "/C:1234", "-c"}) {
    INFO("arg: " << arg);
    const auto settings = parse({arg});
    REQUIRE(settings.options);
    CHECK_FALSE(settings.options->screensaver);
    CHECK_FALSE(settings.options->fullscreen);
  }
  CHECK_FALSE(parse({"/p"}).options);
  CHECK_FALSE(parse({"/p:"}).options);
  CHECK_FALSE(parse({"/c:"}).options);
  CHECK_FALSE(parse({"/s:1"}).options);
  CHECK_FALSE(parse({"/x"}).options);
  CHECK_FALSE(parse({"/screensaver"}).options);
  CHECK_FALSE(parse({"--screensaver", "--selftest"}).options);
}

TEST_CASE("a screensaver ignores the first pointer position and small moves", "[desktop]") {
  hosts::desktop::ScreensaverMotion motion;
  CHECK_FALSE(motion.moved(500.0F, 300.0F));
  CHECK_FALSE(motion.moved(504.0F, 303.0F));
  CHECK_FALSE(motion.moved(496.0F, 297.0F));
  CHECK(motion.moved(508.0F, 300.0F));
  CHECK(motion.moved(500.0F, 290.0F));

  motion.reset(); // The window grew: the same pointer has new coordinates.
  CHECK_FALSE(motion.moved(820.0F, 480.0F));
  CHECK_FALSE(motion.moved(823.0F, 480.0F));
  CHECK(motion.moved(830.0F, 480.0F));
}

TEST_CASE("selftest report evaluation and JSON", "[desktop]") {
  using shell::SelftestReport;
  const shell::FramePercentiles p = shell::frame_percentiles({5.0, 1.0, 3.0, 2.0, 4.0});
  CHECK(p.p50_ms == 3.0);
  CHECK(p.p95_ms == 5.0);
  CHECK(p.p99_ms == 5.0);
  CHECK(shell::frame_percentiles({}).p50_ms == 0.0);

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
  CHECK(shell::evaluate_selftest(good));
  const std::string json = shell::selftest_json(good);
  for (const char* key :
       {"\"status\": \"pass\"", "\"engine\"", "\"frames_rendered\": 30", "\"p50_ms\"", "\"p95_ms\"",
        "\"p99_ms\"", "\"final_scale\"", "\"overlay_hidden_frames\": 20",
        "\"non_black_frames\": 30", "\"audio_source\""}) {
    INFO(key);
    CHECK(json.find(key) != std::string::npos);
  }

  SelftestReport black = good;
  black.non_black_frames = 0;
  CHECK_FALSE(shell::evaluate_selftest(black));

  SelftestReport nan = good;
  nan.timing.p95_ms = std::numeric_limits<double>::quiet_NaN();
  CHECK_FALSE(shell::evaluate_selftest(nan));
  CHECK(shell::selftest_json(nan).find("\"p95_ms\": null") != std::string::npos);

  SelftestReport empty = good;
  empty.frames_rendered = 0;
  CHECK_FALSE(shell::evaluate_selftest(empty));

  SelftestReport never_shown = good;
  never_shown.overlay_visible_frames = 0;
  never_shown.overlay_drawn_frames = 0;
  CHECK_FALSE(shell::evaluate_selftest(never_shown));
}

TEST_CASE("window telemetry skips the warmup and reports FPS, GPU time, and audio", "[desktop]") {
  shell::WindowReport report;
  for (std::uint64_t i = 0; i < shell::WindowReport::kWarmupFrames; ++i) {
    report.add_frame(500.0, 400.0, 300.0); // Shader compilation.
  }
  CHECK(shell::window_json(report).find("\"fps\": 0.000") != std::string::npos);
  for (int i = 0; i < 10; ++i) {
    // A frame whose GPU result has not arrived yet adds no sample.
    report.add_frame(8.0, 2.0, i % 2 == 0 ? std::optional(1.5) : std::nullopt);
  }
  report.audio_banner = "A \"banner\"";
  report.audio_samples = 8;
  report.audio_nonzero_samples = 6;
  const std::string json = shell::window_json(report);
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
  shell::MeteredAudioSource meter(inner);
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
  shell::LoopingAudioSource source(std::make_unique<ports::MemoryAudioSource>(clip, "clip"));
  std::array<float, 10> out{};
  CHECK(source.read(out) == 10);
  CHECK(out[6] == 0.1F); // Wrapped back to the first frame.
  CHECK(source.info().name == "clip");

  const core::WavData synthetic = shell::make_synthetic_audio(1.0);
  CHECK(synthetic.frame_count() == 48000);

  auto inner = std::make_unique<shell::BuiltinPresetRepository>(test_presets());
  shell::PathResolvingRepository resolving(std::move(inner), "presets");
  const std::vector<core::PresetMetadata> presets = resolving.list_presets();
  REQUIRE(presets.size() == 3);
  CHECK(std::filesystem::path(presets[0].path) == std::filesystem::path("presets") / "a.milk");
}

TEST_CASE("a preset pack next to the executable is found", "[desktop]") {
  namespace fs = std::filesystem;
  const fs::path dir = fs::temp_directory_path() / "spectrae_bundled_manifest_test";
  fs::remove_all(dir);
  fs::create_directories(dir / "presets");

  CHECK_FALSE(shell::bundled_manifest(dir).has_value());
  CHECK_FALSE(shell::bundled_manifest({}).has_value());

  std::ofstream(dir / "presets" / "manifest.json") << "{}";
  CHECK(shell::bundled_manifest(dir) == dir / "presets" / "manifest.json");
  fs::remove_all(dir);
}

TEST_CASE("What plays next chooses thumbnails with fallback and applies every click at once",
          "[desktop][mood]") {
  std::vector<core::PresetMetadata> presets{
      {.id = "calm1",
       .name = "First Calm",
       .path = "c1.milk",
       .avg_motion = 0.01F,
       .thumbnail = "thumbs/c1.jpg"},
      {.id = "calm_mashup",
       .name = "Mashup (13)",
       .path = "cm.milk",
       .avg_motion = 0.01F,
       .thumbnail = "thumbs/mashup13.jpg"},
      {.id = "flow1",
       .name = "First Flow",
       .path = "f1.milk",
       .avg_motion = 0.03F,
       .thumbnail = "thumbs/f1.jpg"},
      {.id = "flow_dancer",
       .name = "Fractical dancer (shattered mind)",
       .path = "fd.milk",
       .avg_motion = 0.03F,
       .thumbnail = "thumbs/dancer.jpg"},
      {.id = "wild1",
       .name = "First Wild",
       .path = "w1.milk",
       .avg_motion = 0.06F,
       .thumbnail = "thumbs/w1.jpg",
       .flashes_per_second = 1.0F},
      {.id = "wild_filigree",
       .name = "this pain was saved for you - maggot filigree --- Isosceles edit",
       .path = "wf.milk",
       .avg_motion = 0.07F,
       .thumbnail = "thumbs/filigree.jpg",
       .flashes_per_second = 5.0F},
  };
  Rig rig(presets);
  Controller& controller = rig.controller;
  const ui::UiState& state = controller.state();

  open(controller, UiScreen::Mood);
  REQUIRE(state.mood_thumbnails == std::array<std::string, 3>{"thumbs/mashup13.jpg",
                                                              "thumbs/dancer.jpg",
                                                              "thumbs/filigree.jpg"});

  // Click each mood card and pool button; the sheet stays open and applies immediately.
  click(controller, "mood_calm");
  CHECK(state.screen == UiScreen::Mood);
  CHECK(rig.director().pool() == core::PlaybackPool::Calm);
  CHECK(core::mood_of(*rig.director().current_preset()) == core::Mood::Calm);

  click(controller, "mood_flow");
  CHECK(state.screen == UiScreen::Mood);
  CHECK(rig.director().pool() == core::PlaybackPool::Flow);
  CHECK(core::mood_of(*rig.director().current_preset()) == core::Mood::Flow);

  click(controller, "mood_wild");
  CHECK(state.screen == UiScreen::Mood);
  CHECK(rig.director().pool() == core::PlaybackPool::Wild);
  CHECK(core::mood_of(*rig.director().current_preset()) == core::Mood::Wild);

  click(controller, "pool_everything");
  CHECK(state.screen == UiScreen::Mood);
  CHECK(rig.director().pool() == core::PlaybackPool::Everything);

  // Liked while empty changes nothing and shows the spec message; liking enables it.
  click(controller, "pool_liked");
  CHECK(state.screen == UiScreen::Mood);
  CHECK(rig.director().pool() == core::PlaybackPool::Everything);
  CHECK(state.message == UiMessage::LikedPoolEmpty);
  CHECK(ui::message_text(state.message, controller.input_mode(), ui::Language::English) ==
        "Like a few visuals first");

  // Picking a non-empty pool clears the empty-pool message.
  click(controller, "mood_calm");
  CHECK(state.message == UiMessage::None);
  CHECK(rig.director().pool() == core::PlaybackPool::Calm);

  rig.library().set_favorite("flow1", true);
  click(controller, "pool_liked");
  CHECK(rig.director().pool() == core::PlaybackPool::Liked);
  CHECK(rig.current_id() == "flow1");

  // Click each pace segment and verify it updates the director and settings at once.
  for (const auto& [id, seconds] : {std::pair{"pace_10", 10}, std::pair{"pace_20", 20},
                                    std::pair{"pace_60", 60}, std::pair{"pace_300", 300}}) {
    INFO(id);
    click(controller, id);
    CHECK(state.screen == UiScreen::Mood);
    CHECK(rig.director().auto_advance_seconds() == static_cast<double>(seconds));
    CHECK(controller.settings().auto_advance_seconds == seconds);
    CHECK(state.interval_seconds == seconds);
  }

  // Excluding a fixed preset (hide or skip flashing) falls back to the first visual of that mood.
  REQUIRE(rig.director().select_preset("calm_mashup"));
  controller.dispatch(UiAction::HideVisual);
  open(controller, UiScreen::Mood);
  CHECK(state.mood_thumbnails[0] == "thumbs/c1.jpg");

  rig.director().set_skip_flashing(true);
  controller.tick(0.0);
  CHECK(state.mood_thumbnails[2] == "thumbs/w1.jpg");

  // Tapping outside the panel on the visual closes the sheet.
  controller.handle_pointer_click(10.0F, 10.0F);
  CHECK(state.screen == UiScreen::Controls);
}

TEST_CASE("What plays next empty mood changes nothing and shows No visuals in this mood",
          "[desktop][mood]") {
  std::vector<core::PresetMetadata> presets{
      {.id = "calm1", .name = "Calm", .path = "c1.milk", .avg_motion = 0.01F},
  };
  Rig rig(presets);
  Controller& controller = rig.controller;
  open(controller, UiScreen::Mood);

  click(controller, "mood_wild");
  CHECK(controller.state().screen == UiScreen::Mood);
  CHECK(rig.director().pool() == core::PlaybackPool::Everything);
  CHECK(controller.settings().pool == core::PlaybackPool::Everything);
  CHECK(controller.state().message == UiMessage::MoodPoolEmpty);
  CHECK(ui::message_text(controller.state(), controller.input_mode()) == "No visuals in this mood");
}

TEST_CASE("More opens Settings, whose first row hides the visual with Undo",
          "[desktop][settings]") {
  Rig rig;
  Controller& controller = rig.controller;
  const ui::UiState& state = controller.state();

  controller.handle_key(Key::Space);
  click(controller, "more");
  CHECK(state.screen == UiScreen::Settings);

  // Opening Mood from Settings returns to Settings when closed by Close or clicking outside.
  open(controller, UiScreen::Mood);
  click(controller, "close");
  CHECK(state.screen == UiScreen::Settings);
  open(controller, UiScreen::Mood);
  controller.handle_pointer_click(10.0F, 10.0F);
  CHECK(state.screen == UiScreen::Settings);

  // Never show this preset again advances and offers Undo, which restores the visual.
  click(controller, "close");
  const std::string hidden = rig.current_id();
  click(controller, "hide");
  CHECK(state.screen == UiScreen::Controls);
  CHECK(rig.current_id() != hidden);
  CHECK(state.message == UiMessage::Hidden);
  CHECK(rig.library().hidden_count() == 1U);
  click(controller, "undo");
  CHECK(rig.current_id() == hidden);
  CHECK(rig.library().hidden_count() == 0U);
  CHECK(state.message == UiMessage::None);
}

namespace {

std::set<std::string> hidden_ids(const app::Director& director) {
  std::set<std::string> ids;
  for (const core::PresetMetadata& preset : director.catalog().presets()) {
    if (preset.banned) {
      ids.insert(preset.id);
    }
  }
  return ids;
}

std::vector<core::PresetMetadata> three_of_eight_hidden() {
  std::vector<core::PresetMetadata> presets = numbered_presets(8);
  for (const std::size_t i : {1U, 4U, 6U}) {
    presets[i].banned = true;
  }
  return presets;
}

} // namespace

TEST_CASE("Restore all says how many came back, and Undo hides exactly those again",
          "[desktop][settings][messages]") {
  Rig rig(three_of_eight_hidden());
  Controller& controller = rig.controller;
  const ui::UiState& state = controller.state();
  const std::set<std::string> before{"p1", "p4", "p6"};
  controller.set_viewport(ui::mobile_viewport());
  controller.set_input_mode(ui::InputMode::Touch);
  open(controller, UiScreen::Settings);
  controller.scroll_settings(10000.0F);

  controller.dispatch(UiAction::UnhideAll);
  CHECK(hidden_ids(rig.director()).empty());
  CHECK(state.screen == UiScreen::Settings);
  CHECK(state.message == UiMessage::Restored);
  CHECK(state.custom_message == "Restored 3 visuals");

  // The message takes the taps meant for it, not the rows under it.
  const ui::Rect text = widget_rect(controller, "message_text");
  controller.handle_pointer_click(text.x + 1.0F, text.y + text.h / 2.0F);
  CHECK(state.screen == UiScreen::Settings);
  CHECK_FALSE(controller.settings().show_performance);

  // Pressing again with nothing hidden, or an import result, keeps this Undo. The result waits.
  controller.dispatch(UiAction::UnhideAll);
  controller.show_status_message("Added 2 visuals");
  CHECK(state.custom_message == "Restored 3 visuals");

  click(controller, "undo");
  CHECK(hidden_ids(rig.director()) == before);
  CHECK(state.hidden_count == 3U);
  CHECK(state.message == UiMessage::Custom);
  CHECK(state.custom_message == "Added 2 visuals");
  CHECK(state.screen == UiScreen::Settings);
  controller.tick(4.1);
  CHECK(state.message == UiMessage::None);

  // It outlives Settings and a clean screen, and a restored visual that plays by then goes away.
  controller.handle_key(Key::Space);
  controller.dispatch(UiAction::ToggleKeepScreenClean);
  controller.dispatch(UiAction::UnhideAll);
  controller.handle_key(Key::Escape);
  controller.handle_key(Key::Escape);
  REQUIRE(state.screen == UiScreen::None);
  CHECK(state.message == UiMessage::Restored);
  CHECK(state.custom_message == "Restored 3 visuals");
  REQUIRE(rig.director().select_preset("p4"));
  controller.handle_key(Key::Z);
  CHECK(hidden_ids(rig.director()) == before);
  CHECK_FALSE(before.contains(rig.current_id()));

  // After 6 seconds the visuals stay restored.
  controller.dispatch(UiAction::UnhideAll);
  controller.tick(6.1);
  CHECK(state.message == UiMessage::None);
  controller.handle_key(Key::Z);
  CHECK(hidden_ids(rig.director()).empty());

  // Hiding right after Restore all: the newer Undo wins.
  controller.handle_key(Key::B);
  controller.dispatch(UiAction::UnhideAll);
  CHECK(state.custom_message == "Restored 1 visual");
  controller.handle_key(Key::B);
  CHECK(state.message == UiMessage::Hidden);
  CHECK(state.custom_message.starts_with("Hidden: Preset "));
  controller.handle_key(Key::Z);
  CHECK(hidden_ids(rig.director()).empty());
}

TEST_CASE("a press on a hidden visual restores it without playing it, with Undo",
          "[desktop][library][hidden]") {
  Rig rig(three_of_eight_hidden());
  Controller& controller = rig.controller;
  const ui::UiState& state = controller.state();
  const std::string playing = rig.current_id();
  open(controller, UiScreen::Library);
  // The chip is past the end of the strip. Each click on the last one in view brings the next.
  for (const char* const chip : {"library_chip_flow", "library_chip_wild", "library_chip_hidden"}) {
    click_chip(controller, chip);
  }
  REQUIRE(state.library_filter == ui::LibraryFilter::Hidden);
  click(controller, "library_card_1"); // p4
  CHECK(hidden_ids(rig.director()) == std::set<std::string>{"p1", "p6"});
  CHECK(state.screen == UiScreen::Library);
  CHECK(state.library_filter == ui::LibraryFilter::Hidden);
  CHECK(rig.current_id() == playing);
  CHECK(state.message == UiMessage::Restored);
  CHECK(state.custom_message == "Restored: Preset 4");
  CHECK(state.library_cache->counts.all == 6U);

  // The second tap of a double tap lands on the visual that moved up, and does nothing.
  controller.tick(0.1);
  click(controller, "library_card_1");
  CHECK(hidden_ids(rig.director()) == std::set<std::string>{"p1", "p6"});

  // Undo hides that one again. The list stays.
  click(controller, "undo");
  CHECK(hidden_ids(rig.director()) == std::set<std::string>{"p1", "p4", "p6"});
  CHECK(state.screen == UiScreen::Library);
  CHECK(state.message == UiMessage::None);

  // One after the other: Undo is for the last.
  click(controller, "library_card_0");
  controller.tick(1.0);
  click(controller, "library_card_0");
  CHECK(state.custom_message == "Restored: Preset 4");
  controller.handle_key(Key::Z);
  CHECK(hidden_ids(rig.director()) == std::set<std::string>{"p4", "p6"});

  click(controller, "library_restore_all");
  CHECK(hidden_ids(rig.director()).empty());
  CHECK(state.screen == UiScreen::Library);
  CHECK(state.custom_message == "Restored 2 visuals");
  controller.handle_key(Key::Z);
  CHECK(hidden_ids(rig.director()) == std::set<std::string>{"p4", "p6"});
}

TEST_CASE("the keyboard restores hidden visuals one after the other", "[desktop][focus][hidden]") {
  Rig rig(three_of_eight_hidden());
  Controller& controller = rig.controller;
  const ui::UiState& state = controller.state();
  const auto focus = [&controller] { return controller.layout().focused_id; };
  open(controller, UiScreen::Library);
  controller.dispatch(UiAction::SetLibraryFilter, {.filter = ui::LibraryFilter::Hidden});
  controller.focus_widget("library_card_2"); // The last one.
  controller.handle_key(Key::Up);
  controller.handle_key(Key::Down);
  REQUIRE(state.focus_visible);
  controller.focus_widget("library_card_2");
  controller.handle_key(Key::Enter);
  CHECK(hidden_ids(rig.director()) == std::set<std::string>{"p1", "p4"});
  CHECK(focus() == "library_card_1"); // The last one now.

  // Undo is one press left of the cards, and Right goes back to them.
  controller.handle_key(Key::Left);
  CHECK(focus() == "library_card_0");
  controller.handle_key(Key::Left);
  CHECK(focus() == "undo");
  controller.handle_key(Key::Right);
  CHECK(focus() == "library_card_0");

  controller.tick(1.0);
  controller.handle_key(Key::Enter);
  controller.tick(1.0);
  CHECK(focus() == "library_card_0");
  controller.handle_key(Key::Enter);
  CHECK(hidden_ids(rig.director()).empty());
  CHECK(focus() == "library_chip_hidden"); // Nothing left below it.
  CHECK(state.screen == UiScreen::Library);
}

TEST_CASE("a double tap on Never show this preset again hides one visual",
          "[desktop][messages][hidden]") {
  Rig rig(numbered_presets(8));
  Controller& controller = rig.controller;
  controller.dispatch(UiAction::ShowOverlay);
  click(controller, "hide");
  controller.tick(0.1);
  click(controller, "hide");
  CHECK(rig.library().hidden_count() == 1U);
  controller.tick(0.5); // A second press on purpose.
  click(controller, "hide");
  CHECK(rig.library().hidden_count() == 2U);
}

TEST_CASE("Mood choices survive a restart", "[desktop][mood][settings]") {
  class MemoryStore final : public ports::ISettingsStore {
  public:
    explicit MemoryStore(core::UserSettings& backing) : backing_(backing) {}
    core::UserSettings load() override {
      return backing_;
    }
    bool save(const core::UserSettings& settings) override {
      backing_ = settings;
      return true;
    }

  private:
    core::UserSettings& backing_;
  };

  core::UserSettings persisted;
  std::vector<core::PresetMetadata> presets{
      {.id = "calm1", .name = "Calm", .path = "c1.milk", .avg_motion = 0.01F},
      {.id = "flow1", .name = "Flow", .path = "f1.milk", .avg_motion = 0.03F},
  };

  {
    Rig first(presets);
    shell::SettingsKeeper keeper(std::make_unique<MemoryStore>(persisted));
    first.controller.set_settings(keeper.settings());
    open(first.controller, UiScreen::Mood);
    click(first.controller, "mood_calm");
    click(first.controller, "pace_60");
    keeper.update(first.controller.settings());
    REQUIRE(keeper.flush());
  }

  {
    Rig restarted(presets);
    shell::SettingsKeeper keeper(std::make_unique<MemoryStore>(persisted));
    shell::apply_settings(restarted.director(), keeper.settings());
    restarted.controller.set_settings(keeper.settings());
    open(restarted.controller, UiScreen::Mood);
    CHECK(restarted.director().pool() == core::PlaybackPool::Calm);
    CHECK(restarted.director().auto_advance_seconds() == 60.0);
    CHECK(restarted.controller.state().pool == core::PlaybackPool::Calm);
    CHECK(restarted.controller.state().interval_seconds == 60);
    const ui::LayoutResult layout =
        ui::compute_layout(restarted.controller.state(), restarted.controller.viewport(),
                           restarted.controller.input_mode());
    const auto active = [&](std::string_view id) {
      const auto it = std::find_if(layout.widgets.begin(), layout.widgets.end(),
                                   [id](const ui::WidgetBox& w) { return w.id == id; });
      REQUIRE(it != layout.widgets.end());
      return it->active;
    };
    CHECK(active("mood_calm"));
    CHECK(active("pace_60"));
  }

  // A non-standard interval in settings survives restart and selects none of the four parts.
  persisted.auto_advance_seconds = 45;
  {
    Rig custom(presets);
    shell::SettingsKeeper keeper(std::make_unique<MemoryStore>(persisted));
    shell::apply_settings(custom.director(), keeper.settings());
    custom.controller.set_settings(keeper.settings());
    open(custom.controller, UiScreen::Mood);
    CHECK(custom.director().auto_advance_seconds() == 45.0);
    CHECK(custom.controller.state().interval_seconds == 45);
    const ui::LayoutResult layout = ui::compute_layout(
        custom.controller.state(), custom.controller.viewport(), custom.controller.input_mode());
    for (const std::string_view id : {"pace_10", "pace_20", "pace_60", "pace_300"}) {
      const auto it = std::find_if(layout.widgets.begin(), layout.widgets.end(),
                                   [id](const ui::WidgetBox& w) { return w.id == id; });
      REQUIRE(it != layout.widgets.end());
      CHECK_FALSE(it->active);
    }
  }
}

TEST_CASE("first-run shows once, covers rendering, and persists acceptance",
          "[desktop][first_run]") {
  ports::FixedClock clock(1.0 / 60.0);
  contract::NullVisualizerEngine engine;
  shell::BuiltinPresetRepository repo(test_presets());
  app::Session session(clock, nullptr, &engine, &repo);
  session.start();

  Controller controller;
  controller.set_input_mode(ui::InputMode::Touch);
  controller.set_viewport(ui::mobile_viewport());
  controller.bind_session(&session);
  controller.show_first_run_if_needed();

  REQUIRE(controller.state().screen == UiScreen::FirstRun);
  REQUIRE(controller.visual_covered());
  // Covered ticks never render frames or pick a preset before the warning is accepted.
  session.tick_covered();
  session.tick_covered();
  CHECK(engine.frames_rendered() == 0U);
  CHECK(session.director().current_preset() == nullptr);

  // Accepting sets photosensitivity_accepted and first_run_done and requests permission on touch.
  CHECK(controller.dispatch(UiAction::AcceptFirstRun) == HostRequest::RequestAudioPermission);
  CHECK(controller.settings().photosensitivity_accepted);
  CHECK(controller.settings().first_run_done);
  CHECK(controller.state().screen == UiScreen::None);
  CHECK(controller.state().message == UiMessage::FirstRunHint);

  // Calling show_first_run_if_needed again after acceptance does nothing.
  controller.show_first_run_if_needed();
  CHECK(controller.state().screen == UiScreen::None);

  // On desktop, Start accepts without requesting microphone permission.
  Controller desktop;
  desktop.set_input_mode(ui::InputMode::Pointer);
  desktop.set_viewport(ui::desktop_viewport());
  desktop.show_first_run_if_needed();
  REQUIRE(desktop.state().screen == UiScreen::FirstRun);
  // Enter starts without a Tab first: Start is the screen's one main action.
  CHECK(desktop.handle_key(Key::Enter) == HostRequest::None);
  CHECK(desktop.state().screen == UiScreen::None);
  CHECK(desktop.settings().photosensitivity_accepted);
  CHECK(desktop.settings().first_run_done);
  CHECK(desktop.state().message == UiMessage::FirstRunHint);
}

TEST_CASE("skip flashing switch on first-run affects the first visual picked",
          "[desktop][first_run]") {
  const std::vector<core::PresetMetadata> presets{
      {.id = "flash", .name = "Flashing", .path = "flash.milk", .flashes_per_second = 6.0F},
      {.id = "calm", .name = "Calm", .path = "calm.milk", .flashes_per_second = 1.0F},
  };
  ports::FixedClock clock(1.0 / 60.0);
  contract::NullVisualizerEngine engine;
  shell::BuiltinPresetRepository repo(presets);
  app::Session session(clock, nullptr, &engine, &repo);
  session.start();

  Controller controller;
  controller.set_input_mode(ui::InputMode::Touch);
  controller.set_viewport(ui::mobile_viewport());
  controller.bind_session(&session);
  controller.show_first_run_if_needed();

  CHECK(controller.dispatch(UiAction::ToggleSkipFlashing) == HostRequest::None);
  CHECK(controller.settings().skip_flashing);
  CHECK(controller.state().skip_flashing);
  CHECK(session.director().skip_flashing());

  controller.dispatch(UiAction::AcceptFirstRun);
  session.tick({0, 640, 360});
  REQUIRE(session.director().current_preset() != nullptr);
  CHECK(session.director().current_preset()->id == "calm");
}

TEST_CASE("demo beat starts without permission, is not stored, and can be exited",
          "[desktop][first_run]") {
  Controller controller;
  controller.set_input_mode(ui::InputMode::Touch);
  controller.set_viewport(ui::mobile_viewport());
  controller.set_no_sound_enabled(true);
  controller.show_first_run_if_needed();

  CHECK(controller.dispatch(UiAction::StartDemoBeat) == HostRequest::StartDemoBeat);
  CHECK(controller.settings().photosensitivity_accepted);
  CHECK(controller.settings().first_run_done);
  CHECK(controller.settings().output_device.empty());
  CHECK(controller.demo_mode());
  CHECK(controller.state().screen == UiScreen::None);
  CHECK(controller.state().message == UiMessage::FirstRunHint);

  // Silence timer does not open NoSound while in demo mode.
  controller.tick(30.0);
  CHECK(controller.state().screen == UiScreen::None);

  // Leaving demo mode clears it without modifying stored settings.
  CHECK(controller.exit_demo_mode() == HostRequest::LeaveDemoBeat);
  CHECK_FALSE(controller.demo_mode());

  // DemoAudioSource switches cleanly between a silent source and the synthetic 120 BPM clip.
  core::WavData silent;
  silent.sample_rate = 48000;
  silent.channels = 2;
  silent.samples.assign(4800, 0.0F);
  ports::MemoryAudioSource live(silent, "silent");
  shell::DemoAudioSource mux(&live, 1.0);
  std::array<float, 1920> buf{};
  mux.read(buf);
  CHECK(std::all_of(buf.begin(), buf.end(), [](float s) { return s == 0.0F; }));
  mux.set_demo(true);
  mux.read(buf);
  CHECK(std::any_of(buf.begin(), buf.end(), [](float s) { return s != 0.0F; }));
  mux.set_demo(false);
  live.rewind();
  mux.read(buf);
  CHECK(std::all_of(buf.begin(), buf.end(), [](float s) { return s == 0.0F; }));
}

TEST_CASE("denied permission opens no-sound with Allow access, granting clears it",
          "[desktop][no_sound]") {
  Controller controller;
  controller.set_input_mode(ui::InputMode::Touch);
  controller.set_viewport(ui::mobile_viewport());
  controller.set_no_sound_enabled(true);
  controller.show_first_run_if_needed();

  REQUIRE(controller.dispatch(UiAction::AcceptFirstRun) == HostRequest::RequestAudioPermission);
  controller.set_audio_permission_granted(false);
  CHECK(controller.state().screen == UiScreen::NoSound);
  CHECK(controller.state().audio_permission_missing);

  CHECK(controller.dispatch(UiAction::AllowAudioAccess) == HostRequest::AllowAudioAccess);
  controller.set_audio_permission_granted(true);
  CHECK_FALSE(controller.state().audio_permission_missing);
}

TEST_CASE("no-sound silence timer opens once, respects guards, and closes on sound",
          "[desktop][no_sound]") {
  core::WavData clip;
  clip.sample_rate = 48000;
  clip.channels = 2;
  clip.samples.assign(48000 * 2, 0.0F);
  ports::MemoryAudioSource silence(clip, "silence");
  ports::FixedClock clock(0.1);
  contract::NullVisualizerEngine engine;
  shell::BuiltinPresetRepository repo(test_presets());
  app::Session session(clock, &silence, &engine, &repo);
  session.start();

  Controller controller;
  controller.bind_session(&session);
  controller.set_no_sound_enabled(true);

  // Does not open while another screen is open (use Library, since Controls auto-hides after 5 s).
  open(controller, UiScreen::Library);
  controller.tick(15.0);
  CHECK(controller.state().screen == UiScreen::Library);

  // Does not open with keep_screen_clean.
  controller.handle_key(Key::Escape);
  core::UserSettings clean;
  clean.keep_screen_clean = true;
  controller.set_settings(clean);
  controller.tick(15.0);
  CHECK(controller.state().screen == UiScreen::None);

  // Opens once after 10 s of silence when unobstructed.
  controller.set_settings({});
  controller.tick(9.9);
  CHECK(controller.state().screen == UiScreen::None);
  controller.tick(0.2);
  CHECK(controller.state().screen == UiScreen::NoSound);

  // Sound arriving auto-closes the sheet.
  const core::WavData loud = shell::make_synthetic_audio(1.0);
  ports::MemoryAudioSource music(loud, "music");
  app::Session music_session(clock, &music, &engine, &repo);
  music_session.start();
  music_session.tick({0, 640, 360});
  controller.bind_session(&music_session);
  controller.tick(0.1);
  CHECK(controller.state().screen == UiScreen::None);

  // Does not open a second time after dismissing or auto-closing.
  controller.bind_session(&session);
  controller.tick(20.0);
  CHECK(controller.state().screen == UiScreen::None);
}

TEST_CASE("Use microphone dismisses no-sound and leaves demo mode", "[desktop][no_sound]") {
  Controller controller;
  controller.set_no_sound_enabled(true);
  controller.set_demo_mode(true);
  open(controller, UiScreen::NoSound);
  CHECK(controller.dispatch(UiAction::UseMicrophone) == HostRequest::UseMicrophone);
  CHECK_FALSE(controller.demo_mode());
  CHECK(controller.state().screen == UiScreen::None);

  // Got it dismisses the sheet and prevents the silence timer from opening it again.
  Controller second;
  second.set_no_sound_enabled(true);
  open(second, UiScreen::NoSound);
  CHECK(second.dispatch(UiAction::DismissNoSound) == HostRequest::None);
  CHECK(second.state().screen == UiScreen::None);
  second.tick(20.0);
  CHECK(second.state().screen == UiScreen::None);
}

TEST_CASE("clicking the skip-flashing switch pill on first-run toggles the setting",
          "[desktop][first_run]") {
  Controller controller;
  controller.set_viewport(ui::mobile_viewport());
  controller.show_first_run_if_needed();
  REQUIRE(controller.state().screen == UiScreen::FirstRun);
  REQUIRE_FALSE(controller.settings().skip_flashing);

  const ui::LayoutResult before =
      ui::compute_layout(controller.state(), controller.viewport(), controller.input_mode());
  const ui::WidgetBox* knob = nullptr;
  const ui::WidgetBox* track = nullptr;
  for (const ui::WidgetBox& widget : before.widgets) {
    if (widget.id == "skip_flashing_knob") {
      knob = &widget;
    } else if (widget.id == "skip_flashing_track") {
      track = &widget;
    }
  }
  REQUIRE(knob != nullptr);
  REQUIRE(track != nullptr);
  CHECK(knob->passive);
  CHECK(track->passive);

  // Tap directly on the knob to turn it on.
  click(controller, "skip_flashing_knob");
  CHECK(controller.settings().skip_flashing);
  CHECK(controller.state().skip_flashing);

  // Tap directly on the track to turn it back off.
  click(controller, "skip_flashing_track");
  CHECK_FALSE(controller.settings().skip_flashing);
  CHECK_FALSE(controller.state().skip_flashing);
}

TEST_CASE("Settings controls update live, clamp slider, restore hidden, and survive restart",
          "[desktop][settings]") {
  class MemoryStore final : public ports::ISettingsStore {
  public:
    explicit MemoryStore(core::UserSettings& backing) : backing_(backing) {}
    core::UserSettings load() override {
      return backing_;
    }
    bool save(const core::UserSettings& settings) override {
      backing_ = settings;
      return true;
    }

  private:
    core::UserSettings& backing_;
  };

  core::UserSettings persisted;
  std::vector<core::PresetMetadata> safe_presets{
      {.id = "a",
       .name = "ALPHA",
       .path = "a.milk",
       .tier = core::PresetTier::TvSafe,
       .flashes_per_second = 0.0F},
      {.id = "b",
       .name = "BRAVO",
       .path = "b.milk",
       .tier = core::PresetTier::DesktopOnly,
       .flashes_per_second = 0.0F},
      {.id = "c",
       .name = "CHARLIE",
       .path = "c.milk",
       .tier = core::PresetTier::TvSafe,
       .flashes_per_second = 0.0F},
  };
  {
    Rig rig(safe_presets);
    shell::SettingsKeeper keeper(std::make_unique<MemoryStore>(persisted));
    rig.controller.set_settings(keeper.settings());
    rig.controller.set_viewport(ui::mobile_viewport());
    rig.controller.set_input_mode(ui::InputMode::Touch);
    open(rig.controller, UiScreen::Settings);

    // Switches apply live immediately.
    click(rig.controller, "settings_skip_flashing");
    CHECK(rig.controller.settings().skip_flashing);
    CHECK(rig.director().skip_flashing());

    click(rig.controller, "settings_keep_clean");
    CHECK(rig.controller.settings().keep_screen_clean);
    CHECK(rig.controller.state().keep_screen_clean);

    rig.controller.scroll_settings(10000.0F);
    click(rig.controller, "settings_performance");
    CHECK(rig.controller.settings().show_performance);
    CHECK(rig.controller.state().show_performance);
    rig.controller.scroll_settings(-10000.0F);

    // Bass slider clamps and updates director live.
    rig.controller.dispatch(ui::UiAction::SetBassReaction, {.percent = 999});
    CHECK(rig.controller.settings().bass_reaction_percent == 200);
    CHECK(rig.director().bass_reaction_percent() == 200);
    rig.controller.dispatch(ui::UiAction::SetBassReaction, {.percent = -50});
    CHECK(rig.controller.settings().bass_reaction_percent == 0);
    CHECK(rig.director().bass_reaction_percent() == 0);

    // Arrow keys step the focused slider by 10 without leaving it.
    rig.controller.handle_key(Key::Down); // focus settings_listening
    rig.controller.handle_key(Key::Down); // focus settings_bass_slider
    rig.controller.handle_key(Key::Right);
    CHECK(rig.controller.settings().bass_reaction_percent == 10);
    rig.controller.handle_key(Key::Left);
    rig.controller.handle_key(Key::Left);
    CHECK(rig.controller.settings().bass_reaction_percent == 0);
    rig.controller.dispatch(ui::UiAction::SetBassReaction, {.percent = 130});
    CHECK(rig.director().bass_reaction_percent() == 130);

    // Pointer position along slider sets stepped value.
    const ui::LayoutResult l = ui::compute_layout(rig.controller.state(), rig.controller.viewport(),
                                                  rig.controller.input_mode());
    const ui::Rect s = l.settings_scroll.bass_slider_rect;
    CHECK(rig.controller.set_bass_slider_at(s.x + s.w * 0.5F));
    CHECK(rig.controller.settings().bass_reaction_percent == 100);
    rig.controller.dispatch(ui::UiAction::SetBassReaction, {.percent = 130});

    // Hidden visuals counts user bans only (broken presets excluded) and Restore all clears them.
    rig.library().ban_current();
    REQUIRE(rig.library().hidden_count() == 1U);
    rig.director().skip_broken_current();
    CHECK(rig.library().hidden_count() == 1U);
    rig.controller.dispatch(ui::UiAction::UnhideAll);
    CHECK(rig.library().hidden_count() == 0U);
    CHECK(rig.controller.state().hidden_count == 0U);

    // Persist through SettingsKeeper.
    keeper.update(rig.controller.settings());
    REQUIRE(keeper.flush());
  }

  // Simulate restart: settings survive and apply live.
  {
    Rig restarted;
    shell::SettingsKeeper keeper(std::make_unique<MemoryStore>(persisted));
    shell::apply_settings(restarted.director(), keeper.settings());
    restarted.controller.set_settings(keeper.settings());
    CHECK(restarted.controller.settings().skip_flashing);
    CHECK(restarted.director().skip_flashing());
    CHECK(restarted.controller.settings().keep_screen_clean);
    CHECK(restarted.controller.settings().show_performance);
    CHECK(restarted.controller.settings().bass_reaction_percent == 130);
    CHECK(restarted.director().bass_reaction_percent() == 130);
  }
}

TEST_CASE("Settings Listening to switches sources, handles missing permission, and keeps scroll",
          "[desktop][settings]") {
  Rig rig;
  Controller& controller = rig.controller;
  controller.set_viewport(ui::landscape_phone_viewport());
  controller.set_input_mode(ui::InputMode::Touch);
  open(controller, UiScreen::Settings);

  // Scroll Settings down, open Mood, close Mood -> scroll offset is preserved.
  REQUIRE(controller.scroll_settings(200.0F));
  const float saved_scroll = controller.state().settings_scroll_offset;
  REQUIRE(saved_scroll > 0.0F);
  open(controller, UiScreen::Mood);
  controller.handle_key(Key::Escape);
  CHECK(controller.state().screen == UiScreen::Settings);
  CHECK(controller.state().settings_scroll_offset == Catch::Approx(saved_scroll));

  // Change viewport shape while Settings is open -> keeps clamped scroll offset.
  controller.set_viewport(ui::foldable_viewport());
  CHECK(controller.state().screen == UiScreen::Settings);
  const float max_fold =
      ui::compute_layout(controller.state(), controller.viewport(), controller.input_mode())
          .settings_scroll.max_scroll;
  CHECK(controller.state().settings_scroll_offset ==
        Catch::Approx(std::min(saved_scroll, max_fold)));

  // Listening to opens SoundSource and switches between Device, Microphone, and Demo beat.
  controller.set_microphone_supported(true);
  controller.set_viewport(ui::mobile_viewport());
  controller.scroll_settings(-10000.0F);
  click(controller, "settings_listening");
  CHECK(controller.state().screen == UiScreen::SoundSource);

  const ui::LayoutResult sound_layout =
      ui::compute_layout(controller.state(), controller.viewport(), controller.input_mode());
  const auto tap_id = [&](std::string_view id) {
    const auto it = std::find_if(sound_layout.widgets.begin(), sound_layout.widgets.end(),
                                 [id](const ui::WidgetBox& w) { return w.id == id; });
    REQUIRE(it != sound_layout.widgets.end());
    return controller.handle_pointer_click(it->rect.x + it->rect.w * 0.5F,
                                           it->rect.y + it->rect.h * 0.5F);
  };
  const core::UserSettings before = controller.settings();
  CHECK(tap_id("sound_microphone") == shell::HostRequest::UseMicrophone);
  CHECK(controller.settings() == before); // The microphone lasts for this run only.
  CHECK_FALSE(controller.demo_mode());

  CHECK(tap_id("sound_demo_beat") == shell::HostRequest::StartDemoBeat);
  CHECK(controller.demo_mode());
  CHECK(controller.state().screen == UiScreen::SoundSource);

  CHECK(tap_id("sound_device_0") == shell::HostRequest::UseDevice);
  CHECK_FALSE(controller.demo_mode());

  // Closing SoundSource returns to Settings.
  controller.handle_key(Key::Escape);
  CHECK(controller.state().screen == UiScreen::Settings);

  // Missing permission makes the row button request AllowAudioAccess instead of opening
  // SoundSource.
  controller.set_audio_permission_granted(false);
  const ui::LayoutResult perm_layout =
      ui::compute_layout(controller.state(), controller.viewport(), controller.input_mode());
  const auto allow_it =
      std::find_if(perm_layout.widgets.begin(), perm_layout.widgets.end(),
                   [](const ui::WidgetBox& w) { return w.id == "settings_listening"; });
  REQUIRE(allow_it != perm_layout.widgets.end());
  CHECK(allow_it->label == "Allow");
  CHECK(controller.handle_pointer_click(allow_it->rect.x + allow_it->rect.w * 0.5F,
                                        allow_it->rect.y + allow_it->rect.h * 0.5F) ==
        shell::HostRequest::AllowAudioAccess);
  CHECK(controller.state().screen == UiScreen::Settings);

  // Re-opening Settings from Controls resets scroll offset to 0.
  controller.dispatch(ui::UiAction::CloseScreen);
  CHECK(controller.state().screen == UiScreen::Controls);
  open(controller, UiScreen::Settings);
  CHECK(controller.state().settings_scroll_offset == 0.0F);
}

namespace {

// About as many visuals as the starter pack has, with thumbnails, moods, and a few likes.
std::vector<core::PresetMetadata> tv_pack() {
  std::vector<core::PresetMetadata> presets = numbered_presets(100);
  for (std::size_t i = 0; i < presets.size(); ++i) {
    presets[i].avg_motion = i % 3U == 0U ? 0.01F : i % 3U == 1U ? 0.03F : 0.08F;
    presets[i].thumbnail = "thumb_" + std::to_string(i);
    presets[i].favorite = i == 4 || i == 17 || i == 29;
  }
  return presets;
}

// A running session on a Fire TV with a remote.
struct TvRig : Rig {
  TvRig() : Rig(tv_pack()) {
    controller.set_viewport(ui::tv_viewport());
    controller.set_input_mode(ui::InputMode::DPad);
    core::UserSettings settings;
    settings.photosensitivity_accepted = true;
    settings.first_run_done = true;
    controller.set_settings(settings);
  }

  [[nodiscard]] ui::LayoutResult layout() const {
    return ui::compute_layout(controller.state(), controller.viewport(), controller.input_mode());
  }
  [[nodiscard]] std::string focus() const {
    return layout().focused_id;
  }
  void press_key(Key key, int times = 1) {
    for (int i = 0; i < times; ++i) {
      controller.handle_key(key);
    }
  }
  // Every screen of the TV passes every lint, however the focus got there.
  void check_lint() const {
    const ui::LintReport report = ui::lint_layout(layout());
    for (const ui::LintViolation& violation : report.violations) {
      FAIL_CHECK(violation.widget_id << ": " << violation.message);
    }
  }
};

} // namespace

TEST_CASE("the TV hint shows for 8 seconds or until the first key", "[desktop][tv]") {
  {
    TvRig rig;
    rig.controller.show_first_run_if_needed();
    CHECK(rig.controller.state().start_hint);
    CHECK(rig.controller.state().has_content());
    rig.controller.tick(7.9);
    CHECK(rig.controller.state().start_hint);
    rig.controller.tick(0.2);
    CHECK_FALSE(rig.controller.state().start_hint);
    CHECK_FALSE(rig.controller.state().has_content());
  }
  {
    // The first key ends it and still does its job.
    TvRig rig;
    rig.controller.show_first_run_if_needed();
    const std::string first = rig.current_id();
    rig.controller.handle_key(Key::Right);
    CHECK_FALSE(rig.controller.state().start_hint);
    CHECK(rig.current_id() != first);
    CHECK(rig.controller.state().screen == UiScreen::None);
  }
  {
    // OK shows the controls and the hint is gone.
    TvRig rig;
    rig.controller.show_first_run_if_needed();
    rig.controller.handle_key(Key::Enter);
    CHECK_FALSE(rig.controller.state().start_hint);
    CHECK(rig.controller.state().screen == UiScreen::Controls);
  }
  {
    // After the first-run screen, not before.
    TvRig rig;
    rig.controller.set_settings(core::UserSettings{});
    rig.controller.show_first_run_if_needed();
    REQUIRE(rig.controller.state().screen == UiScreen::FirstRun);
    CHECK_FALSE(rig.controller.state().start_hint);
    rig.controller.dispatch(UiAction::AcceptFirstRun);
    CHECK(rig.controller.state().screen == UiScreen::None);
    CHECK(rig.controller.state().start_hint);
    CHECK(rig.controller.state().message == UiMessage::None);
  }
  {
    // A phone has none.
    Rig rig;
    rig.controller.set_viewport(ui::mobile_viewport());
    core::UserSettings settings;
    settings.photosensitivity_accepted = true;
    rig.controller.set_settings(settings);
    rig.controller.show_first_run_if_needed();
    CHECK_FALSE(rig.controller.state().start_hint);
  }
}

TEST_CASE("with the controls hidden the remote changes, likes, opens, and leaves",
          "[desktop][tv]") {
  TvRig rig;
  const std::string first = rig.current_id();
  rig.press_key(Key::Right);
  const std::string second = rig.current_id();
  CHECK(second != first);
  rig.press_key(Key::Left);
  CHECK(rig.current_id() == first);
  CHECK(rig.controller.state().screen == UiScreen::None);

  const bool liked = rig.session.director().current_preset()->favorite;
  rig.press_key(Key::Up);
  CHECK(rig.session.director().current_preset()->favorite != liked);
  CHECK(rig.controller.state().screen == UiScreen::None);

  rig.press_key(Key::Enter); // OK.
  CHECK(rig.controller.state().screen == UiScreen::Controls);
  CHECK(rig.focus() == "next");
  rig.press_key(Key::Escape); // Back hides the controls.
  CHECK(rig.controller.state().screen == UiScreen::None);

  rig.press_key(Key::Down);
  CHECK(rig.controller.state().screen == UiScreen::Library);
  rig.press_key(Key::Escape);
  CHECK(rig.controller.state().screen == UiScreen::Controls);
  rig.press_key(Key::Escape);
  CHECK(rig.controller.state().screen == UiScreen::None);
  CHECK(rig.controller.handle_key(Key::Escape) == HostRequest::Quit); // Back leaves.
}

TEST_CASE("the remote reaches every TV control and the focus returns after a sheet",
          "[desktop][tv][focus]") {
  TvRig rig;
  rig.press_key(Key::Enter);
  REQUIRE(rig.focus() == "next");

  // Right walks the row; every control is one press away from the last.
  const std::array<std::string_view, 8> row{
      "hide", "favorite", "presets_drawer", "prev", "play_pause_lock", "next", "more", "mood"};
  while (rig.focus() != row.front()) {
    rig.press_key(Key::Left);
  }
  std::vector<std::string> seen;
  for (std::size_t i = 0; i < row.size(); ++i) {
    seen.push_back(rig.focus());
    rig.press_key(Key::Right);
  }
  CHECK(seen == std::vector<std::string>(row.begin(), row.end()));
  CHECK(rig.focus() == "hide"); // Wrapped.
  rig.check_lint();

  // OK on Library, Mood, and More opens them. Back closes them with the focus where it was.
  for (const auto& [id, screen] :
       {std::pair{"presets_drawer", UiScreen::Library}, std::pair{"mood", UiScreen::Mood},
        std::pair{"more", UiScreen::Settings}}) {
    INFO("button=" << id);
    while (rig.focus() != id) {
      rig.press_key(Key::Right);
    }
    rig.press_key(Key::Enter);
    REQUIRE(rig.controller.state().screen == screen);
    rig.check_lint();
    rig.press_key(Key::Escape);
    CHECK(rig.controller.state().screen == UiScreen::Controls);
    CHECK(rig.focus() == id);
  }

  // Like, Stay, Previous, and Next act on the visual.
  while (rig.focus() != "favorite") {
    rig.press_key(Key::Left);
  }
  const bool liked = rig.session.director().current_preset()->favorite;
  rig.press_key(Key::Enter);
  CHECK(rig.session.director().current_preset()->favorite != liked);
  while (rig.focus() != "play_pause_lock") {
    rig.press_key(Key::Right);
  }
  rig.press_key(Key::Enter);
  CHECK(rig.session.director().is_locked());
  rig.press_key(Key::Right);
  CHECK(rig.focus() == "next");
  rig.press_key(Key::Enter);
  const std::string after_next = rig.current_id();
  rig.press_key(Key::Left);
  rig.press_key(Key::Left);
  CHECK(rig.focus() == "prev");
  rig.press_key(Key::Enter);
  CHECK(rig.current_id() != after_next);
}

TEST_CASE("sheets on a TV: Back closes them, with More focused again after Settings",
          "[desktop][tv][focus]") {
  TvRig rig;
  rig.press_key(Key::Enter);
  for (const UiScreen sheet : {UiScreen::Mood, UiScreen::Settings, UiScreen::Library}) {
    rig.controller.dispatch(UiAction::OpenScreen, {.screen = sheet});
    rig.check_lint();
    rig.press_key(Key::Escape);
    CHECK(rig.controller.state().screen == UiScreen::Controls);
  }
  // More -> Settings -> Back: Controls, with More focused again.
  while (rig.focus() != "more") {
    rig.press_key(Key::Right);
  }
  rig.press_key(Key::Enter);
  REQUIRE(rig.controller.state().screen == UiScreen::Settings);
  rig.check_lint();
  rig.press_key(Key::Escape);
  CHECK(rig.controller.state().screen == UiScreen::Controls);
  CHECK(rig.focus() == "more");

  // No sound yet, over the visual: Back closes it.
  rig.controller.dispatch(UiAction::HideOverlay);
  rig.controller.set_no_sound_enabled(true);
  rig.controller.tick(10.5);
  REQUIRE(rig.controller.state().screen == UiScreen::NoSound);
  rig.check_lint();
  rig.press_key(Key::Escape);
  CHECK(rig.controller.state().screen == UiScreen::None); // Back to the visual.
}

TEST_CASE("a library of 100 on a TV: every visual is reachable and OK plays it",
          "[desktop][tv][library]") {
  TvRig rig;
  rig.press_key(Key::Down);
  REQUIRE(rig.controller.state().screen == UiScreen::Library);
  REQUIRE(rig.controller.state().visuals.size() == 100U);
  CHECK(rig.controller.state().library_cache != nullptr);

  const auto visual_of = [&rig](const std::string& card) -> std::string {
    const std::vector<ui::TvRowItems> rows =
        ui::tv_rows(rig.controller.state().visuals, ui::LibraryFilter::All);
    const std::optional<ui::TvCardRef> ref = ui::tv_card_ref(card);
    REQUIRE(ref.has_value());
    const std::optional<std::size_t> index = ui::tv_card_visual(rows, *ref);
    REQUIRE(index.has_value());
    return rig.controller.state().visuals[*index].id;
  };

  // The library opens on the playing visual.
  CHECK(visual_of(rig.focus()) == rig.current_id());
  rig.check_lint();

  // Go to the top left, then walk every row to its end.
  rig.press_key(Key::Up, 4);
  rig.press_key(Key::Left, 40);
  CHECK(rig.focus() == ui::tv_card_id(ui::TvRow::Liked, 0));
  std::set<std::string> visuals;
  std::set<std::string> cards;
  for (std::size_t row = 0; row < 4U; ++row) {
    rig.press_key(Key::Left, 40);
    for (int step = 0; step < 40; ++step) {
      const std::string card = rig.focus();
      cards.insert(card);
      visuals.insert(visual_of(card));
      rig.check_lint();
      rig.press_key(Key::Right);
      if (rig.focus() == card) {
        break;
      }
    }
    rig.press_key(Key::Down);
  }
  CHECK(visuals.size() == 100U);
  CHECK(cards.size() == 103U); // 100 and the 3 liked ones again.

  // Rows remember their column: three to the right in Calm, then Down, Right, and back Up.
  rig.press_key(Key::Up, 4);
  rig.press_key(Key::Down); // Calm.
  rig.press_key(Key::Left, 40);
  rig.press_key(Key::Right, 3);
  CHECK(rig.focus() == ui::tv_card_id(ui::TvRow::Calm, 3));
  rig.press_key(Key::Down); // Flow had the focus in its last card, and still remembers it.
  CHECK(rig.focus() == ui::tv_card_id(ui::TvRow::Flow, 32));
  rig.press_key(Key::Left, 4);
  rig.press_key(Key::Up);
  CHECK(rig.focus() == ui::tv_card_id(ui::TvRow::Calm, 3));
  rig.press_key(Key::Down);
  CHECK(rig.focus() == ui::tv_card_id(ui::TvRow::Flow, 28));
  rig.check_lint();

  // The preview is the focused card's thumbnail, and nothing is loaded yet.
  const std::string focused_visual = visual_of(rig.focus());
  const std::string playing = rig.current_id();
  const ui::LayoutResult layout = rig.layout();
  for (const ui::WidgetBox& w : layout.widgets) {
    if (w.id == "tv_preview") {
      CHECK(w.image_key == "thumb_" + focused_visual.substr(1));
    }
  }
  CHECK(rig.current_id() == playing);

  // OK plays it and shows the controls.
  rig.press_key(Key::Enter);
  CHECK(rig.current_id() == focused_visual);
  CHECK(rig.controller.state().screen == UiScreen::Controls);
}

TEST_CASE("the TV library scrolls its rows and keeps the focus in view", "[desktop][tv][library]") {
  TvRig rig;
  rig.press_key(Key::Down);
  rig.press_key(Key::Up, 4);
  rig.press_key(Key::Down, 2); // Flow, 33 cards.
  rig.press_key(Key::Left, 40);
  const ui::UiState& state = rig.controller.state();
  CHECK(state.tv_row_scroll[static_cast<std::size_t>(ui::TvRow::Flow)] == 0.0F);
  rig.press_key(Key::Right, 9);
  CHECK(rig.focus() == ui::tv_card_id(ui::TvRow::Flow, 9));
  const float scrolled = state.tv_row_scroll[static_cast<std::size_t>(ui::TvRow::Flow)];
  CHECK(scrolled > 0.0F);
  CHECK(state.tv_row_columns[static_cast<std::size_t>(ui::TvRow::Flow)] == 9U);
  rig.check_lint();

  // Going back one card does not move the row: it only scrolls when the focus would leave.
  rig.press_key(Key::Left);
  CHECK(state.tv_row_scroll[static_cast<std::size_t>(ui::TvRow::Flow)] == Catch::Approx(scrolled));
  rig.press_key(Key::Left, 8);
  CHECK(state.tv_row_scroll[static_cast<std::size_t>(ui::TvRow::Flow)] == 0.0F);

  // Closing and reopening starts over at the playing visual.
  rig.press_key(Key::Escape);
  rig.press_key(Key::Escape);
  rig.press_key(Key::Down);
  CHECK(state.screen == UiScreen::Library);
  CHECK(rig.focus() != ui::tv_card_id(ui::TvRow::Flow, 9));
}

TEST_CASE("the bass slider does not react under a message", "[desktop][settings][messages]") {
  Rig rig(three_of_eight_hidden());
  Controller& controller = rig.controller;
  ui::Viewport split = ui::mobile_viewport();
  split.height = 600; // Split screen: the slider starts below the message.
  controller.set_viewport(split);
  controller.set_input_mode(ui::InputMode::Touch);
  open(controller, UiScreen::Settings);
  controller.dispatch(UiAction::UnhideAll);
  const ui::Rect message = widget_rect(controller, "message");
  const float x = message.x + message.w / 2.0F;
  const float y = message.y + message.h / 2.0F;
  controller.scroll_settings(widget_rect(controller, "settings_bass_slider").y +
                             widget_rect(controller, "settings_bass_slider").h / 2.0F - y);
  CHECK_FALSE(controller.is_point_in_settings_slider(x, y));
  controller.tick(6.1);
  CHECK(controller.is_point_in_settings_slider(x, y));
}

TEST_CASE("on a TV Restore all moves the focus to Undo and back to its row",
          "[desktop][tv][focus]") {
  TvRig rig;
  rig.library().ban_current();
  const std::set<std::string> before = hidden_ids(rig.director());
  REQUIRE(before.size() == 1U);
  const ui::UiState& state = rig.controller.state();
  rig.controller.dispatch(UiAction::OpenScreen, {.screen = UiScreen::Settings});
  const auto to_restore = [&rig] {
    for (int i = 0; i < 20 && rig.focus() != "settings_restore_hidden"; ++i) {
      rig.press_key(Key::Down);
      rig.check_lint();
    }
    REQUIRE(rig.focus() == "settings_restore_hidden");
  };
  to_restore();
  rig.press_key(Key::Enter);
  CHECK(rig.focus() == "undo");
  CHECK(hidden_ids(rig.director()).empty());
  rig.check_lint();
  // Leaving Undo keeps the place in the list.
  rig.press_key(Key::Right);
  CHECK(rig.focus() == "settings_performance"); // Nothing is hidden, so that row has no button.
  rig.press_key(Key::Left);
  CHECK(rig.focus() == "undo");
  rig.press_key(Key::Enter);
  CHECK(hidden_ids(rig.director()) == before);
  CHECK(state.screen == UiScreen::Settings);
  CHECK(rig.focus() == "settings_restore_hidden");
  CHECK(state.settings_scroll_offset > 0.0F);
  rig.check_lint();

  // The focus also goes back when the time is up, and Back still leads to the controls.
  rig.press_key(Key::Enter);
  REQUIRE(rig.focus() == "undo");
  rig.controller.tick(6.1);
  CHECK(rig.focus() == "settings_performance"); // Nothing is hidden, so that row has no button.
  rig.check_lint();
  rig.press_key(Key::Escape);
  CHECK(state.screen == UiScreen::Controls);
}

TEST_CASE("on a TV the focus moves to Undo when it appears and OK presses it",
          "[desktop][tv][focus]") {
  TvRig rig;
  const std::string playing = rig.current_id();
  rig.press_key(Key::Enter);
  while (rig.focus() != "hide") {
    rig.press_key(Key::Right);
  }
  rig.press_key(Key::Enter); // Never show this preset again.
  CHECK(rig.current_id() != playing);
  CHECK(rig.controller.state().screen == UiScreen::Controls);
  CHECK(rig.controller.state().message == UiMessage::Hidden);
  CHECK(rig.focus() == "undo");
  rig.check_lint();
  // The panel waits for it for its full 6 seconds, even though the focus is on Undo.
  rig.controller.tick(5.0);
  CHECK(rig.controller.state().message == UiMessage::Hidden);
  rig.press_key(Key::Enter);
  CHECK(rig.current_id() == playing);
  CHECK(rig.controller.state().message == UiMessage::None);
}

namespace {

// Presets 0, 3, 6, ... are Calm, 1, 4, 7, ... Flow, and 2, 5, 8, ... Wild.
std::vector<core::PresetMetadata> mooded_presets(int count) {
  std::vector<core::PresetMetadata> presets = numbered_presets(count);
  for (int i = 0; i < count; ++i) {
    presets[static_cast<std::size_t>(i)].avg_motion = (i % 3 == 0)   ? 0.001F
                                                      : (i % 3 == 1) ? 0.03F
                                                                     : 0.5F;
  }
  return presets;
}

bool chip_selected(const Controller& controller, ui::LibraryFilter filter) {
  const std::string id = ui::library_chip_id(filter);
  for (const ui::WidgetBox& w : controller.layout().widgets) {
    if (w.id == id) {
      return w.active;
    }
  }
  FAIL("chip not found: " << id);
  return false;
}

// The only chip that is selected, or the test fails.
void check_only_selected(const Controller& controller, ui::LibraryFilter filter) {
  for (const ui::LibraryFilter other :
       {ui::LibraryFilter::All, ui::LibraryFilter::Liked, ui::LibraryFilter::Calm,
        ui::LibraryFilter::Flow, ui::LibraryFilter::Wild, ui::LibraryFilter::Hidden}) {
    INFO(ui::library_filter_label(other, ui::Language::English));
    CHECK(chip_selected(controller, other) == (other == filter));
  }
}

TEST_CASE("the frame limit applies at once by click and by keyboard", "[desktop][settings]") {
  Rig rig;
  Controller& controller = rig.controller;
  controller.set_viewport(ui::mobile_viewport());
  controller.set_input_mode(ui::InputMode::Touch);
  open(controller, UiScreen::Settings);
  controller.scroll_settings(100000.0F);
  CHECK(controller.settings().frame_limit_fps == 0);
  for (const auto& [id, fps] :
       {std::pair{"frame_limit_180", 180}, std::pair{"frame_limit_120", 120},
        std::pair{"frame_limit_60", 60}, std::pair{"frame_limit_30", 30},
        std::pair{"frame_limit_none", 0}}) {
    const std::uint64_t revision = controller.revision();
    click(controller, id);
    CHECK(controller.settings().frame_limit_fps == fps);
    CHECK(controller.state().frame_limit_fps == fps);
    CHECK(controller.revision() > revision);
  }
  controller.dispatch(UiAction::SetFrameLimit, {.fps = 45});
  CHECK(controller.settings().frame_limit_fps == 0);

  controller.focus_widget("frame_limit_none");
  controller.handle_key(Key::Right); // The first arrow shows the focus.
  for (const char* next :
       {"frame_limit_180", "frame_limit_120", "frame_limit_60", "frame_limit_30"}) {
    controller.handle_key(Key::Right);
    CHECK(controller.layout().focused_id == next);
  }
  controller.handle_key(Key::Enter);
  CHECK(controller.settings().frame_limit_fps == 30);
}

TEST_CASE("the V-sync row says what the driver does", "[desktop][settings]") {
  Rig rig;
  Controller& controller = rig.controller;
  controller.set_viewport(ui::desktop_viewport());
  open(controller, UiScreen::Settings);
  const auto has = [&controller](std::string_view id) {
    const ui::LayoutResult layout = controller.layout();
    return std::any_of(layout.widgets.begin(), layout.widgets.end(),
                       [id](const ui::WidgetBox& widget) { return widget.id == id; });
  };
  // A host without a choice, such as Android.
  CHECK_FALSE(has("settings_vsync_title"));
  controller.dispatch(UiAction::ToggleVsync);
  CHECK(controller.settings().vsync);

  controller.set_vsync_in_use(true);
  REQUIRE(has("settings_vsync"));
  controller.focus_widget("settings_vsync");
  controller.press_widget("settings_vsync");
  CHECK_FALSE(controller.settings().vsync);
  CHECK(controller.state().vsync == false);
  controller.set_vsync_in_use(false);
  CHECK(has("settings_vsync"));
  controller.press_widget("settings_vsync");
  CHECK(controller.settings().vsync);

  // The driver refuses: the row shows what is so, without a switch, and the choice stays stored.
  controller.press_widget("settings_vsync");
  controller.set_vsync_in_use(true);
  CHECK(controller.state().vsync == true);
  CHECK(controller.state().vsync_refused);
  CHECK_FALSE(controller.settings().vsync);
  CHECK(has("settings_vsync_title"));
  CHECK_FALSE(has("settings_vsync"));
  CHECK(controller.layout().focused_id == "frame_limit_none");
  controller.dispatch(UiAction::ToggleVsync);
  CHECK_FALSE(controller.settings().vsync);
}

} // namespace

TEST_CASE("the library maps every pool to its chip", "[desktop][library]") {
  CHECK(ui::library_filter_for_pool(core::PlaybackPool::Everything) == ui::LibraryFilter::All);
  CHECK(ui::library_filter_for_pool(core::PlaybackPool::Liked) == ui::LibraryFilter::Liked);
  CHECK(ui::library_filter_for_pool(core::PlaybackPool::Calm) == ui::LibraryFilter::Calm);
  CHECK(ui::library_filter_for_pool(core::PlaybackPool::Flow) == ui::LibraryFilter::Flow);
  CHECK(ui::library_filter_for_pool(core::PlaybackPool::Wild) == ui::LibraryFilter::Wild);
}

TEST_CASE("opening the library selects the chip of the pool that plays", "[desktop][library]") {
  struct Case {
    core::PlaybackPool pool;
    ui::LibraryFilter filter;
  };
  const Case cases[] = {
      {core::PlaybackPool::Everything, ui::LibraryFilter::All},
      {core::PlaybackPool::Liked, ui::LibraryFilter::Liked},
      {core::PlaybackPool::Calm, ui::LibraryFilter::Calm},
      {core::PlaybackPool::Flow, ui::LibraryFilter::Flow},
      {core::PlaybackPool::Wild, ui::LibraryFilter::Wild},
  };
  for (const ui::Viewport& viewport :
       {ui::desktop_viewport(), ui::narrow_phone_viewport(), ui::mobile_viewport()}) {
    for (const Case& c : cases) {
      INFO(viewport.name << " " << ui::library_filter_label(c.filter, ui::Language::English));
      Rig rig(mooded_presets(36));
      Controller& controller = rig.controller;
      const ui::UiState& state = controller.state();
      controller.set_viewport(viewport);
      rig.library().set_favorite("p4", true);
      REQUIRE(rig.director().set_pool(c.pool));
      controller.tick(0.0);

      controller.handle_key(Key::D);
      REQUIRE(state.screen == UiScreen::Library);
      CHECK(state.library_filter == c.filter);
      REQUIRE(state.library_cache != nullptr);
      CHECK(state.library_cache->filter == c.filter);
      check_only_selected(controller, c.filter);
      CHECK(state.pool == c.pool);
    }
  }
}

TEST_CASE("the library opens on the chip scrolled into view and the playing visual in the list",
          "[desktop][library]") {
  Rig rig(mooded_presets(60));
  Controller& controller = rig.controller;
  const ui::UiState& state = controller.state();
  controller.set_input_mode(ui::InputMode::Touch);
  controller.set_viewport(ui::narrow_phone_viewport());
  REQUIRE(rig.director().set_pool(core::PlaybackPool::Wild));
  REQUIRE(rig.director().select_preset("p56")); // The last Wild visual.
  controller.tick(0.0);

  controller.handle_key(Key::D);
  REQUIRE(state.library_filter == ui::LibraryFilter::Wild);
  const ui::LayoutResult layout = controller.layout();
  REQUIRE(layout.library_scroll.chips_max_scroll > 0.0F);
  CHECK(state.library_chip_scroll_offset > 0.0F);
  const ui::Rect chip = widget_rect(controller, "library_chip_wild");
  const ui::Rect& strip = layout.library_scroll.chips_rect;
  CHECK(chip.x >= strip.x - 0.5F);
  CHECK(chip.x + chip.w <= strip.x + strip.w + 0.5F);

  // The list starts where the playing visual is, among the Wild ones only.
  REQUIRE(layout.library_scroll.filtered_count == 20U);
  REQUIRE(layout.library_scroll.max_scroll > 0.0F);
  CHECK(state.library_scroll_offset > 0.0F);
  const std::optional<std::size_t> position =
      ui::find_filtered_position(state.visuals, ui::LibraryFilter::Wild, "p56");
  REQUIRE(position.has_value());
  const std::string card = ui::library_card_id(*position);
  const ui::Rect card_rect = widget_rect(controller, card);
  CHECK(card_rect.y + card_rect.h > layout.library_scroll.grid_rect.y);
  CHECK(card_rect.y < layout.library_scroll.grid_rect.y + layout.library_scroll.grid_rect.h);
}

TEST_CASE("the library opens with a whole row at the top and the playing visual in view",
          "[desktop][library]") {
  struct Case {
    ui::Viewport viewport;
    ui::InputMode input;
  };
  const Case cases[] = {
      {ui::desktop_viewport(), ui::InputMode::Pointer},
      {{"small_window", 700, 420, 1.0F, false}, ui::InputMode::Pointer},
      {ui::mobile_viewport(), ui::InputMode::Touch},
      {ui::landscape_phone_viewport(), ui::InputMode::Touch},
      {ui::foldable_viewport(), ui::InputMode::Touch},
  };
  constexpr std::size_t kVisuals = 60;
  for (const Case& c : cases) {
    Rig rig(numbered_presets(kVisuals));
    Controller& controller = rig.controller;
    controller.set_input_mode(c.input);
    controller.set_viewport(c.viewport);
    for (const std::size_t playing : {std::size_t{0}, std::size_t{29}, kVisuals - 1U}) {
      INFO(c.viewport.name << " playing " << playing);
      REQUIRE(rig.director().select_preset("p" + std::to_string(playing)));
      controller.tick(0.0);
      open(controller, UiScreen::Library);
      const ui::LibraryScrollInfo scroll = controller.layout().library_scroll;
      const ui::Rect grid = scroll.grid_rect;
      REQUIRE(grid.h >= scroll.row_height);

      const ui::Rect card = widget_rect(controller, ui::library_card_id(playing));
      CHECK(card.y >= grid.y - 0.1F);
      CHECK(card.y + card.h <= grid.y + grid.h + 0.1F);

      if (playing == kVisuals - 1U) {
        CHECK(scroll.scroll_offset == Catch::Approx(scroll.max_scroll));
      } else {
        const float rows = scroll.scroll_offset / scroll.row_stride;
        CHECK(rows == Catch::Approx(std::round(rows)).margin(0.001));
        CHECK((scroll.scroll_offset > 0.0F) == (playing > 0U));
      }
      controller.dispatch(UiAction::CloseScreen);
    }
  }
}

TEST_CASE("reopening the library follows the pool as it changed", "[desktop][library]") {
  Rig rig(mooded_presets(12));
  Controller& controller = rig.controller;
  const ui::UiState& state = controller.state();

  controller.handle_key(Key::D);
  CHECK(state.library_filter == ui::LibraryFilter::All);
  controller.handle_key(Key::Escape);

  // A chip chosen last time is not remembered: the pool decides.
  controller.handle_key(Key::D);
  controller.dispatch(UiAction::SetLibraryFilter, {.filter = ui::LibraryFilter::Calm});
  controller.handle_key(Key::Escape);
  REQUIRE(rig.director().set_pool(core::PlaybackPool::Wild));
  controller.tick(0.0);
  controller.handle_key(Key::D);
  CHECK(state.library_filter == ui::LibraryFilter::Wild);
  check_only_selected(controller, ui::LibraryFilter::Wild);
  controller.handle_key(Key::Escape);

  REQUIRE(rig.director().set_pool(core::PlaybackPool::Everything));
  controller.tick(0.0);
  controller.handle_key(Key::D);
  CHECK(state.library_filter == ui::LibraryFilter::All);
  REQUIRE(state.library_cache != nullptr);
  CHECK(state.library_cache->filter == ui::LibraryFilter::All);
  check_only_selected(controller, ui::LibraryFilter::All);
}

TEST_CASE("a pool without visuals opens the library on All", "[desktop][library]") {
  // Only Calm visuals: a Wild pool cannot be set, and a Liked pool needs a liked visual.
  std::vector<core::PresetMetadata> presets = numbered_presets(4);
  for (core::PresetMetadata& preset : presets) {
    preset.avg_motion = 0.001F;
  }
  Rig rig(presets);
  Controller& controller = rig.controller;
  const ui::UiState& state = controller.state();
  REQUIRE(rig.director().set_pool(core::PlaybackPool::Calm));
  rig.library().set_favorite("p1", true);
  REQUIRE(rig.director().set_pool(core::PlaybackPool::Liked));
  controller.tick(0.0);
  controller.handle_key(Key::D);
  CHECK(state.library_filter == ui::LibraryFilter::Liked);
  controller.handle_key(Key::Escape);

  // The liked visual is unliked while the pool is still Liked: no list left to show.
  rig.library().set_favorite("p1", false);
  REQUIRE(rig.director().pool() == core::PlaybackPool::Liked);
  controller.tick(0.0);
  controller.handle_key(Key::D);
  CHECK(state.library_filter == ui::LibraryFilter::All);
  REQUIRE(state.library_cache != nullptr);
  CHECK(state.library_cache->filter == ui::LibraryFilter::All);
  check_only_selected(controller, ui::LibraryFilter::All);
  CHECK(state.library_scroll_offset == 0.0F);
}

TEST_CASE("the TV library keeps its rows whatever the pool", "[desktop][library]") {
  Rig rig(mooded_presets(12));
  Controller& controller = rig.controller;
  const ui::UiState& state = controller.state();
  controller.set_viewport(ui::tv_viewport());
  controller.set_input_mode(ui::InputMode::DPad);
  rig.library().set_favorite("p4", true);
  for (const core::PlaybackPool pool :
       {core::PlaybackPool::Liked, core::PlaybackPool::Calm, core::PlaybackPool::Wild}) {
    REQUIRE(rig.director().set_pool(pool));
    controller.tick(0.0);
    controller.handle_key(Key::D);
    REQUIRE(state.screen == UiScreen::Library);
    // No chips on TV, and a filter would hide the rows the remote cannot bring back.
    CHECK(state.library_filter == ui::LibraryFilter::All);
    CHECK(ui::tv_rows(state.visuals, state.library_filter).size() > 1U);
    controller.handle_key(Key::Escape);
  }
}

TEST_CASE("tapping a library chip never changes the pool", "[desktop][library]") {
  Rig rig(mooded_presets(12));
  Controller& controller = rig.controller;
  const ui::UiState& state = controller.state();
  rig.library().set_favorite("p4", true);
  controller.dispatch(UiAction::SetPool, {.pool = core::PlaybackPool::Calm});
  controller.handle_key(Key::D);
  REQUIRE(state.library_filter == ui::LibraryFilter::Calm);
  const std::string playing = rig.current_id();

  for (const ui::LibraryFilter filter :
       {ui::LibraryFilter::Wild, ui::LibraryFilter::Liked, ui::LibraryFilter::All,
        ui::LibraryFilter::Flow, ui::LibraryFilter::Hidden, ui::LibraryFilter::Calm}) {
    INFO(ui::library_filter_label(filter, ui::Language::English));
    const ui::Rect strip = controller.layout().library_scroll.chips_rect;
    controller.scroll_library_chips(widget_rect(controller, ui::library_chip_id(filter)).x -
                                    strip.x);
    click_chip(controller, ui::library_chip_id(filter));
    CHECK(state.library_filter == filter);
    check_only_selected(controller, filter);
    CHECK(rig.director().pool() == core::PlaybackPool::Calm);
    CHECK(state.pool == core::PlaybackPool::Calm);
    CHECK(controller.settings().pool == core::PlaybackPool::Calm);
    CHECK(rig.current_id() == playing);
  }

  // Closing and reopening still follows the pool, not the last chip.
  controller.handle_key(Key::Escape);
  controller.handle_key(Key::D);
  CHECK(state.library_filter == ui::LibraryFilter::Calm);
}

TEST_CASE("after Restore all on a phone, hiding works again at once",
          "[desktop][settings][spectrum]") {
  for (const bool with_last_resort : {true, false}) {
    CAPTURE(with_last_resort);
    ports::FixedClock clock(1.0);
    contract::NullVisualizerEngine engine;
    shell::BuiltinPresetRepository repository(presets_and_bars());
    app::DirectorConfig config;
    if (with_last_resort) {
      config.last_resort_id = kBars;
    }
    app::Session session(clock, nullptr, &engine, &repository, nullptr, nullptr, config);
    app::Director& director = session.director();
    session.start();
    session.tick({0, 640, 360});
    Controller controller;
    controller.set_viewport(ui::mobile_viewport());
    controller.set_input_mode(ui::InputMode::Touch);
    controller.bind_session(&session);
    const ui::UiState& state = controller.state();
    const auto frame = [&] {
      session.tick({0, 640, 360});
      controller.tick(0.016);
    };
    for (int i = 0; i < 4; ++i) {
      controller.handle_key(Key::B);
    }
    REQUIRE(session.library().hidden_count() == 4U);
    REQUIRE((director.current_preset() != nullptr) == with_last_resort);
    open(controller, UiScreen::Settings);
    frame();

    controller.dispatch(UiAction::UnhideAll);
    frame();
    REQUIRE(session.library().hidden_count() == 0U);
    REQUIRE(director.current_preset() != nullptr);
    REQUIRE(state.can_hide);
    const std::string playing = director.current_preset()->id;
    controller.handle_key(Key::Escape);
    click(controller, "hide");
    CHECK(session.library().hidden_count() == 1U);
    CHECK(state.screen == UiScreen::Controls);
    CHECK(state.message == UiMessage::Hidden);
    CHECK(director.current_preset()->id != playing);
  }
}

TEST_CASE("the music controls send their command and keep the panel open", "[desktop][music]") {
  using ports::MediaCommand;
  contract::FakeMediaControl media;
  Rig rig;
  Controller& controller = rig.controller;
  controller.set_media_control(&media);
  controller.dispatch(UiAction::ShowOverlay);
  const std::string visual = rig.current_id();

  controller.tick(4.0);
  CHECK(click(controller, "music_next") == HostRequest::None);
  controller.tick(4.0); // Without the press the controls would hide after 5 seconds.
  CHECK(controller.state().screen == UiScreen::Controls);
  click(controller, "music_prev");
  controller.press_widget("music_play_pause"); // TalkBack.
  CHECK(media.sent ==
        std::vector{MediaCommand::Next, MediaCommand::Previous, MediaCommand::PlayPause});
  CHECK(rig.current_id() == visual);
  CHECK_FALSE(controller.state().locked);
  controller.tick(5.0);
  CHECK(controller.state().screen == UiScreen::None);
}

TEST_CASE("the play button follows the player at a low rate", "[desktop][music]") {
  contract::FakeMediaControl media;
  Controller controller;
  controller.set_media_control(&media);
  controller.tick(1.0);
  CHECK(media.reads == 0); // Nothing shows the answer.

  media.playing = true;
  controller.dispatch(UiAction::ShowOverlay);
  controller.tick(0.01);
  CHECK(controller.state().music_playing == true); // From the first frame.
  const std::uint64_t revision = controller.revision();
  for (int i = 0; i < 100; ++i) {
    controller.tick(0.01);
  }
  CHECK(media.reads <= 4);

  // The player needs a moment to stop: the next look waits for it.
  const int reads = media.reads;
  controller.press_widget("music_play_pause");
  controller.tick(0.4);
  CHECK(media.reads == reads);
  media.playing = false;
  controller.tick(0.2);
  CHECK(controller.state().music_playing == false);
  CHECK(controller.revision() > revision);

  // With nothing to play, a press changes nothing.
  controller.press_widget("music_play_pause");
  controller.tick(0.6);
  CHECK(controller.state().music_playing == false);
  CHECK(controller.state().message == UiMessage::None);

  open(controller, UiScreen::Settings);
  const int before = media.reads;
  controller.tick(2.0);
  CHECK(media.reads == before);
}

TEST_CASE("without media control there are no music controls", "[desktop][music]") {
  Controller controller;
  controller.dispatch(UiAction::ShowOverlay);
  controller.tick(0.1);
  CHECK_FALSE(controller.state().music_controls);
  CHECK(controller.dispatch(UiAction::NextSong) == HostRequest::None);
}

namespace {

// What a reader of the layout sees, so that any stale part shows as a difference.
std::string fingerprint(const ui::LayoutResult& layout) {
  std::ostringstream out;
  const auto rect = [&out](const ui::Rect& r) {
    out << r.x << ',' << r.y << ',' << r.w << ',' << r.h << ' ';
  };
  const auto color = [&out](const ui::ColorRgba& c) {
    out << int{c.r} << ',' << int{c.g} << ',' << int{c.b} << ',' << int{c.a} << ' ';
  };
  out << layout.viewport.width << 'x' << layout.viewport.height << ' '
      << static_cast<int>(layout.input_mode) << static_cast<int>(layout.language)
      << layout.focus_visible << layout.visual_covered << layout.focused_id << '\n';
  rect(layout.drawer_rect);
  rect(layout.library_scroll.grid_rect);
  out << layout.library_scroll.scroll_offset << ' ' << layout.library_scroll.chips_scroll_offset
      << ' ' << layout.library_scroll.filtered_count << ' ';
  for (const float scroll : layout.library_scroll.tv_row_scroll) {
    out << scroll << ' ';
  }
  rect(layout.settings_scroll.content_rect);
  out << layout.settings_scroll.scroll_offset << ' ' << layout.settings_scroll.max_scroll << '\n';
  for (const ui::WidgetBox& w : layout.widgets) {
    out << w.id << w.visible << w.focusable << ' ';
    rect(w.rect);
  }
  for (const ui::DrawCmd& command : layout.draw_list.commands) {
    out << '\n' << command.index() << ' ' << int{ui::surface_of(command)} << ' ';
    if (const auto* box = std::get_if<ui::DrawRectCmd>(&command)) {
      rect(box->rect);
      color(box->fill_rgba);
      color(box->border_rgba);
    } else if (const auto* text = std::get_if<ui::DrawTextCmd>(&command)) {
      out << text->text << ' ' << text->x << ' ' << text->y << ' ';
      color(text->color_rgba);
    } else if (const auto* icon = std::get_if<ui::DrawIconCmd>(&command)) {
      out << static_cast<int>(icon->icon) << ' ';
      rect(icon->rect);
      color(icon->tint_rgba);
    } else if (const auto* image = std::get_if<ui::DrawImageCmd>(&command)) {
      out << image->key << ' ';
      rect(image->rect);
    }
  }
  return out.str();
}

// layout() is what a layout computed now would be.
void check_layout_is_fresh(const Controller& controller) {
  CHECK(fingerprint(controller.layout()) ==
        fingerprint(ui::compute_layout(controller.state(), controller.viewport(),
                                       controller.input_mode())));
}

} // namespace

TEST_CASE("one layout serves every reader until something changes", "[desktop][layout]") {
  Rig rig;
  Controller& controller = rig.controller;
  controller.set_input_mode(ui::InputMode::Touch);
  open(controller, UiScreen::Settings);
  controller.tick(1.0);

  const ui::LayoutResult* const first = &controller.layout();
  const std::uint64_t revision = controller.revision();
  // A touch down asks all of these.
  controller.handle_pointer_motion(400.0F, 300.0F);
  (void)controller.can_pull_drawer(400.0F, 300.0F);
  (void)controller.is_point_in_settings_slider(400.0F, 300.0F);
  (void)controller.is_point_in_settings(400.0F, 300.0F);
  (void)controller.is_point_on_visual(400.0F, 300.0F);
  controller.tick(0.01);
  CHECK(controller.revision() == revision);
  CHECK(&controller.layout() == first);

  controller.dispatch(UiAction::ToggleSkipFlashing);
  CHECK(controller.revision() != revision);
  check_layout_is_fresh(controller);
}

TEST_CASE("the layout follows the viewport and the input mode", "[desktop][layout]") {
  for (const UiScreen screen : {UiScreen::Controls, UiScreen::Library, UiScreen::Settings}) {
    INFO("screen " << static_cast<int>(screen));
    Rig rig(numbered_presets(60));
    Controller& controller = rig.controller;
    open(controller, screen);
    const auto changes = [&controller](const auto& change) {
      const std::string before = fingerprint(controller.layout());
      change();
      CHECK(fingerprint(controller.layout()) != before);
      check_layout_is_fresh(controller);
    };
    ui::Viewport viewport = controller.viewport();
    const auto set_viewport = [&] { controller.set_viewport(viewport); };
    viewport.width = 1000;
    changes(set_viewport);
    viewport.density_scale = 1.25F;
    changes(set_viewport);
    viewport.text_scale = 1.3F;
    changes(set_viewport);
    viewport.insets = {.left = 60.0F, .top = 40.0F, .right = 60.0F, .bottom = 40.0F};
    changes(set_viewport);
    changes([&] { controller.set_input_mode(ui::InputMode::DPad); });
    changes([&] { controller.set_input_mode(ui::InputMode::Touch); });
    changes([&] { controller.set_language(ui::Language::Italian); });
  }
}

TEST_CASE("the layout is never stale, whatever the input", "[desktop][layout]") {
  const ui::Viewport viewport = GENERATE(ui::desktop_viewport(), ui::mobile_viewport(),
                                         ui::landscape_phone_viewport(), ui::tv_viewport());
  INFO(viewport.name);
  std::vector<core::PresetMetadata> presets = numbered_presets(40);
  presets[3].favorite = presets[9].favorite = true;
  Rig rig(std::move(presets), 0.05);
  contract::FakeMediaControl media;
  Controller& controller = rig.controller;
  controller.set_viewport(viewport);
  controller.set_input_mode(ui::default_input_mode(viewport));
  controller.set_media_control(&media);
  controller.set_microphone_supported(true);
  auto info = std::make_shared<ui::AppInfo>();
  info->version = "1.0";
  info->licenses.push_back({.title = ui::words::kAbout,
                            .about = ui::words::kAbout,
                            .text = std::make_shared<const ui::LongText>(std::string(9000, 'x'))});
  controller.set_app_info(info);

  constexpr std::array kScreens{UiScreen::Controls, UiScreen::Library, UiScreen::Mood,
                                UiScreen::Settings, UiScreen::NoSound, UiScreen::SoundSource,
                                UiScreen::About,    UiScreen::License, UiScreen::Settings,
                                UiScreen::Library,  UiScreen::FirstRun};
  std::minstd_rand random(251); // The same steps on every platform: only operator() is used.
  const auto pick = [&random](std::size_t count) { return random() % count; };
  std::set<UiScreen> seen;
  for (int step = 0; step < 1500; ++step) {
    const std::size_t action = pick(24);
    const auto x = static_cast<float>(pick(viewport.width));
    const auto y = static_cast<float>(pick(viewport.height));
    INFO("step " << step << " action " << action);
    switch (action) {
    case 0:
    case 1:
    case 2: {
      const UiScreen screen = kScreens[pick(kScreens.size())];
      if (controller.state().screen == UiScreen::FirstRun && pick(4) == 0U) {
        controller.dispatch(UiAction::CloseScreen); // Until then nothing else opens.
      }
      if (screen == UiScreen::License) {
        controller.dispatch(UiAction::OpenScreen, {.screen = UiScreen::About}); // Its only way in.
      }
      controller.dispatch(UiAction::OpenScreen, {.screen = screen});
      break;
    }
    case 3:
      controller.handle_pointer_click(x, y);
      break;
    case 4:
      controller.handle_pointer_motion(x, y);
      break;
    case 5:
    case 6:
    case 7:
      controller.handle_key(static_cast<Key>(pick(static_cast<std::size_t>(Key::Z) + 1U)));
      break;
    case 8:
      controller.scroll_by_wheel(static_cast<float>(pick(7)) - 3.0F);
      break;
    case 9:
      controller.scroll_library_chips(static_cast<float>(pick(200)) - 100.0F);
      break;
    case 10: {
      const std::vector<ui::WidgetBox>& widgets = controller.layout().widgets;
      if (!widgets.empty()) {
        const std::string id = widgets[pick(widgets.size())].id;
        pick(2) == 0U ? controller.focus_widget(id) : void(controller.press_widget(id));
      }
      break;
    }
    case 11:
      controller.set_fullscreen(pick(2) == 0U);
      break;
    case 12:
      controller.set_language(pick(2) == 0U ? ui::Language::English : ui::Language::Italian);
      break;
    case 13:
      controller.set_audio_label(pick(2) == 0U ? "AUDIO: MICROPHONE" : "AUDIO: DEVICE");
      break;
    case 14:
      controller.set_audio_banner(pick(2) == 0U ? "" : "No device");
      break;
    case 15:
      controller.set_audio_output_devices(std::vector<ui::AudioDeviceOption>(
          pick(12), ui::AudioDeviceOption{.id = "d", .label = "Speakers"}));
      break;
    case 16:
      controller.set_frame_stats(static_cast<float>(30U + pick(3)), 1.0F);
      break;
    case 17:
      controller.set_audio_permission_granted(pick(2) == 0U);
      break;
    case 18:
      controller.set_vsync_in_use(pick(2) == 0U);
      break;
    case 19:
      controller.set_microphone_supported(pick(2) == 0U);
      controller.set_import_supported(pick(2) == 0U);
      break;
    case 20:
      controller.show_status_message(std::string(1U + pick(20), 'm'));
      break;
    case 21:
      controller.grab_drawer();
      controller.pull_drawer(static_cast<float>(pick(300)));
      controller.release_drawer(pick(2) == 0U);
      break;
    case 22: {
      ui::Viewport other = viewport;
      other.width -= static_cast<std::uint32_t>(pick(3)) * 20U;
      controller.set_viewport(other);
      break;
    }
    default:
      media.playing = pick(2) == 0U;
      rig.session.tick({0, 640, 360});
      controller.tick(0.05);
      break;
    }
    seen.insert(controller.state().screen);
    const std::string cached = fingerprint(controller.layout());
    const std::string fresh = fingerprint(
        ui::compute_layout(controller.state(), controller.viewport(), controller.input_mode()));
    REQUIRE(cached == fresh);
    // Asked again without a change, it is the same object.
    REQUIRE(&controller.layout() == &controller.layout());
  }
  CHECK(seen.size() == ui::kUiScreenCount);
}

TEST_CASE("a press that does nothing on the first-run screen still clears the focus ring at once",
          "[desktop][layout]") {
  const bool pointer = GENERATE(true, false);
  INFO("pointer " << pointer);
  Controller controller;
  open(controller, UiScreen::FirstRun);
  controller.handle_key(Key::Tab);
  REQUIRE(controller.state().focus_visible);
  const std::uint64_t revision = controller.revision();

  if (pointer) {
    controller.handle_pointer_click(2.0F, 2.0F); // Beside the buttons.
  } else {
    controller.press_widget("next"); // Of the controls, not of this screen.
  }
  CHECK(controller.state().screen == UiScreen::FirstRun);
  CHECK_FALSE(controller.state().focus_visible);
  CHECK(controller.revision() == revision + 1U);
  // What one reader holds survives the next one.
  const ui::LayoutResult* const first = &controller.layout();
  CHECK(&controller.layout() == first);
}

TEST_CASE("the wheel moves half a row of the library and one row of a list", "[desktop][layout]") {
  Rig rig(numbered_presets(200));
  Controller& controller = rig.controller;
  CHECK_FALSE(controller.scroll_by_wheel(-1.0F)); // Nothing open.
  open(controller, UiScreen::Controls);
  CHECK_FALSE(controller.scroll_by_wheel(-1.0F));

  open(controller, UiScreen::Library);
  controller.scroll_library(-1e6F);
  CHECK_FALSE(controller.scroll_by_wheel(1.0F)); // At the top already.
  CHECK(controller.scroll_by_wheel(-1.0F));
  CHECK(controller.state().library_scroll_offset ==
        Catch::Approx(controller.layout().library_scroll.row_stride * 0.5F));
  CHECK(controller.scroll_by_wheel(1.0F));
  CHECK(controller.state().library_scroll_offset == 0.0F);
  CHECK_FALSE(controller.scroll_by_wheel(0.0F));

  open(controller, UiScreen::Settings);
  CHECK(controller.scroll_by_wheel(-1.0F));
  CHECK(controller.state().settings_scroll_offset ==
        Catch::Approx(controller.layout().settings_scroll.item_stride));
  CHECK_FALSE(controller.scroll_by_wheel(std::numeric_limits<float>::quiet_NaN()));
}

TEST_CASE("leaving full screen changes the controls at once", "[desktop][layout]") {
  Controller controller;
  open(controller, UiScreen::Controls);
  const std::uint64_t revision = controller.revision();
  controller.set_fullscreen(!controller.state().fullscreen);
  CHECK(controller.revision() == revision + 1U);
  check_layout_is_fresh(controller);
}

TEST_CASE("changing any field a layout draws bumps the revision", "[desktop][layout]") {
  std::vector<core::PresetMetadata> presets = numbered_presets(30);
  presets[0].favorite = true;
  presets[1].flashes_per_second = 10.0;
  Rig rig(std::move(presets));
  contract::FakeMediaControl media;
  Controller& controller = rig.controller;
  controller.set_media_control(&media);
  controller.set_microphone_supported(true);
  auto info = std::make_shared<ui::AppInfo>();
  info->version = "1.0";
  info->licenses.push_back({.title = ui::words::kAbout,
                            .about = ui::words::kAbout,
                            .text = std::make_shared<const ui::LongText>(std::string(4000, 'a'))});
  info->licenses.push_back({.title = ui::words::kSettings,
                            .about = ui::words::kSettings,
                            .text = std::make_shared<const ui::LongText>(std::string(4000, 'b'))});
  controller.set_app_info(info);

  const auto expect_bump = [&controller](std::string_view label, const auto& change) {
    INFO(label);
    const std::uint64_t before = controller.revision();
    change();
    CHECK(controller.revision() > before);
    check_layout_is_fresh(controller);
  };

  // Controls: visual change, like, lock, fullscreen, music state, countdown, message, hover, focus,
  // language, performance readout.
  open(controller, UiScreen::Controls);
  controller.tick(1.0);
  expect_bump("next visual", [&] { controller.dispatch(UiAction::NextPreset); });
  expect_bump("like", [&] { controller.dispatch(UiAction::ToggleFavorite); });
  expect_bump("lock", [&] { controller.dispatch(UiAction::ToggleLock); });
  expect_bump("fullscreen", [&] { controller.set_fullscreen(!controller.state().fullscreen); });
  expect_bump("music playing", [&] {
    media.playing = true;
    controller.tick(0.6);
  });
  expect_bump("status message", [&] { controller.show_status_message("Imported 1 visual"); });
  expect_bump("focus", [&] { controller.handle_key(Key::Tab); });
  expect_bump("language", [&] { controller.set_language(ui::Language::Italian); });
  expect_bump("performance readout", [&] {
    controller.dispatch(UiAction::ToggleShowPerformance);
    controller.set_frame_stats(48.0F, 0.75F);
  });
  expect_bump("audio source label in readout",
              [&] { controller.set_audio_label("AUDIO: MICROPHONE"); });

  // Fields not drawn on the current screen do not bump the revision.
  {
    controller.dispatch(UiAction::ToggleShowPerformance);
    const std::uint64_t steady = controller.revision();
    controller.set_frame_stats(55.0F, 0.50F);
    CHECK(controller.revision() == steady);
  }

  // FirstRun: skip_flashing.
  open(controller, UiScreen::FirstRun);
  controller.tick(1.0);
  expect_bump("first-run skip flashing",
              [&] { controller.dispatch(UiAction::ToggleSkipFlashing); });
  controller.dispatch(UiAction::AcceptFirstRun);

  // NoSound: audio_permission_missing.
  open(controller, UiScreen::NoSound);
  controller.tick(1.0);
  expect_bump("no-sound permission", [&] { controller.set_audio_permission_granted(false); });
  controller.set_audio_permission_granted(true);

  // Library: filter, scroll, skip_flashing.
  open(controller, UiScreen::Library);
  controller.tick(1.0);
  expect_bump("library filter", [&] {
    controller.dispatch(UiAction::SetLibraryFilter, {.filter = ui::LibraryFilter::Liked});
  });
  expect_bump("library filter all", [&] {
    controller.dispatch(UiAction::SetLibraryFilter, {.filter = ui::LibraryFilter::All});
  });
  expect_bump("library scroll", [&] { controller.scroll_library(120.0F); });
  expect_bump("library skip flashing", [&] { controller.dispatch(UiAction::ToggleSkipFlashing); });

  // Mood: pool, interval.
  open(controller, UiScreen::Mood);
  controller.tick(1.0);
  expect_bump("mood pool",
              [&] { controller.dispatch(UiAction::SetPool, {.pool = core::PlaybackPool::Calm}); });
  expect_bump("mood pace", [&] { controller.dispatch(UiAction::SetPace, {.seconds = 60}); });

  // Settings: bass reaction, keep screen clean, vsync, frame limit, import supported, audio banner,
  // scroll.
  open(controller, UiScreen::Settings);
  controller.tick(1.0);
  expect_bump("settings bass",
              [&] { controller.dispatch(UiAction::SetBassReaction, {.percent = 140}); });
  expect_bump("settings clean", [&] { controller.dispatch(UiAction::ToggleKeepScreenClean); });
  expect_bump("settings vsync", [&] { controller.set_vsync_in_use(false); });
  expect_bump("settings frame limit",
              [&] { controller.dispatch(UiAction::SetFrameLimit, {.fps = 60}); });
  expect_bump("settings import", [&] { controller.set_import_supported(false); });
  controller.set_audio_label("AUDIO: PULSE");
  expect_bump("settings audio banner", [&] { controller.set_audio_banner("Fallback active"); });
  expect_bump("settings scroll", [&] { controller.scroll_settings(80.0F); });

  // SoundSource: devices, demo mode.
  open(controller, UiScreen::SoundSource);
  controller.tick(1.0);
  expect_bump("sound source devices", [&] {
    controller.set_audio_output_devices({{.id = "dev1", .label = "Headphones"}});
  });
  expect_bump("sound source label", [&] { controller.set_audio_label("AUDIO: MICROPHONE"); });

  // About & License: scroll, license index.
  open(controller, UiScreen::About);
  controller.tick(1.0);
  expect_bump("about scroll", [&] { controller.scroll_settings(60.0F); });
  open(controller, UiScreen::License);
  controller.tick(1.0);
  expect_bump("license scroll", [&] { controller.scroll_settings(60.0F); });
  open(controller, UiScreen::About);
  expect_bump("license switch", [&] {
    controller.dispatch(UiAction::OpenScreen, {.screen = UiScreen::License, .license = 1});
  });
}
