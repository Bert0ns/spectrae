#include "app/session.hpp"
#include "hosts/desktop/desktop_cli.hpp"
#include "hosts/desktop/desktop_controller.hpp"
#include "hosts/desktop/host_support.hpp"
#include "hosts/desktop/overlay_layer.hpp"
#include "ports/i_clock.hpp"
#include "ui/layout.hpp"

#include "contract/null_visualizer_engine.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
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

TEST_CASE("UiState lists the playable presets starting at the current one", "[desktop]") {
  Rig rig;
  const ui::UiState& state = rig.controller.state();
  // Hidden by default: drawer is not scanned until opened.
  CHECK(state.drawer_presets.empty());

  rig.controller.handle_key(Key::D);
  REQUIRE(state.overlay_visible);
  REQUIRE(state.preset_drawer_open);
  REQUIRE(state.drawer_presets.size() == 3);
  CHECK(state.drawer_presets.front() == state.preset_name);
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

TEST_CASE("sync fast-paths while hidden and refreshes drawer on state changes", "[desktop]") {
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

  // Opening the drawer populates the slice starting at the current preset.
  controller.handle_key(Key::D);
  REQUIRE(state.drawer_presets.size() == 3);
  const std::string first_name = state.preset_name;
  CHECK(state.drawer_presets.front() == first_name);
  const std::uint64_t open_rev = controller.revision();

  // Unchanged ticks while open do not bump revision.
  controller.tick(1.0 / 60.0);
  CHECK(controller.revision() == open_rev);

  // Switching presets while open refreshes the drawer slice to start at the new current preset.
  controller.handle_key(Key::Right);
  CHECK(state.preset_name != first_name);
  REQUIRE(state.drawer_presets.size() == 3);
  CHECK(state.drawer_presets.front() == state.preset_name);
  CHECK(controller.revision() > open_rev);

  // Banning removes the banned preset from the refreshed drawer slice.
  controller.handle_key(Key::B);
  REQUIRE(state.drawer_presets.size() == 2);
  CHECK(state.drawer_presets.front() == state.preset_name);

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

  // Clicking a preset-drawer row jumps directly to that preset and keeps the overlay/drawer open.
  REQUIRE(controller.state().drawer_presets.size() >= 2);
  const std::string before_row_click = rig.current_id();
  const std::string expected_name = controller.state().drawer_presets[1];
  const ui::Rect row1 = widget_rect(controller, "drawer_item_1");
  controller.handle_pointer_click(row1.x + row1.w / 2.0F, row1.y + row1.h / 2.0F);
  CHECK(controller.state().overlay_visible);
  CHECK(controller.state().preset_drawer_open);
  CHECK(rig.current_id() != before_row_click);
  CHECK(controller.state().preset_name == expected_name);
  CHECK(controller.state().drawer_presets.front() == expected_name);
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

  // Same size and revision, but a new density or input mode re-rasterizes.
  ui::Viewport dense = controller.viewport();
  dense.density_scale = 2.0F;
  CHECK(layer.refresh(controller.state(), dense, controller.revision()));
  CHECK_FALSE(layer.refresh(controller.state(), dense, controller.revision()));
  CHECK(layer.refresh(controller.state(), dense, controller.revision(), ui::InputMode::Touch));
  CHECK_FALSE(
      layer.refresh(controller.state(), dense, controller.revision(), ui::InputMode::Touch));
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
