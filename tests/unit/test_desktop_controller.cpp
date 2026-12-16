#include "app/session.hpp"
#include "hosts/desktop/desktop_cli.hpp"
#include "hosts/desktop/desktop_controller.hpp"
#include "hosts/desktop/host_support.hpp"
#include "hosts/desktop/overlay_layer.hpp"
#include "ports/i_clock.hpp"
#include "ui/layout.hpp"

#include "contract/null_visualizer_engine.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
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
  CHECK(state.preset_name == rig.session.director().current_preset()->name);

  const std::string first = rig.current_id();
  rig.controller.handle_key(Key::Right);
  CHECK(rig.current_id() != first);
  CHECK_FALSE(state.overlay_visible);
  CHECK(state.preset_name == rig.session.director().current_preset()->name);

  rig.controller.handle_key(Key::Left);
  CHECK(rig.current_id() == first);

  rig.controller.handle_key(Key::L);
  CHECK(state.is_locked);
  CHECK(rig.session.director().is_locked());

  rig.controller.handle_key(Key::V);
  CHECK(state.is_favorite);

  const std::string before_ban = rig.current_id();
  rig.controller.handle_key(Key::B);
  CHECK(rig.current_id() != before_ban);
  CHECK(rig.session.director().catalog().find(before_ban)->banned);
}

TEST_CASE("UiState lists the playable presets starting at the current one", "[desktop]") {
  Rig rig;
  const ui::UiState& state = rig.controller.state();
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
  CHECK_FALSE(layer.refresh(controller.state(), controller.viewport(), controller.revision()));
}

TEST_CASE("desktop CLI defaults and flags", "[desktop][cli]") {
  const auto defaults = parse({});
  REQUIRE(defaults.options);
  CHECK_FALSE(defaults.options->selftest);
  CHECK(defaults.options->fullscreen);
  CHECK(defaults.options->frames == 120);
  CHECK(defaults.options->width == 640);
  CHECK(defaults.options->height == 360);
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
  CHECK(o.size_given);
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
