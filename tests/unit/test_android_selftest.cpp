#include "app/director.hpp"
#include "hosts/android/selftest.hpp"
#include "hosts/desktop/desktop_controller.hpp"
#include "hosts/desktop/host_support.hpp"

#include "contract/null_visualizer_engine.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

using namespace spectrae;
using hosts::android::parse_selftest_args;
using hosts::android::Selftest;
using hosts::android::SelftestArgs;
using hosts::android::SelftestOptions;
using hosts::desktop::DesktopController;

namespace {

constexpr double kFrame = 1.0 / 60.0;

SelftestArgs parse(std::vector<const char*> argv) {
  argv.insert(argv.begin(), "app_process");
  return parse_selftest_args(argv);
}

SelftestOptions short_run() {
  SelftestOptions options;
  options.frames = 180;
  options.seconds = 1.0;
  options.run_id = "r1";
  options.out_path = "report.json";
  return options;
}

std::vector<std::uint8_t> solid(std::uint8_t value) {
  return std::vector<std::uint8_t>(16, value);
}

// Runs a whole selftest at 60 FPS with sampled frames alternating between two grays.
void drive(Selftest& test, DesktopController& controller, std::uint8_t a, std::uint8_t b) {
  bool odd = false;
  while (!test.finished()) {
    test.before_frame(controller);
    if (test.wants_pixel_sample()) {
      test.add_pixel_sample(solid(odd ? a : b));
      odd = !odd;
    }
    controller.tick(kFrame);
    test.add_frame(kFrame, 4.0, controller.state().overlay_visible());
  }
}

bool contains(const std::string& text, const std::string& part) {
  return text.find(part) != std::string::npos;
}

} // namespace

TEST_CASE("selftest args are off unless --selftest is given", "[android][selftest]") {
  REQUIRE_FALSE(parse({}).enabled);
  REQUIRE_FALSE(parse({"--frames", "90"}).enabled);
}

TEST_CASE("selftest args parse every flag", "[android][selftest]") {
  const SelftestArgs args =
      parse({"--selftest", "--frames", "90", "--seconds", "2.5", "--hold", "1", "--engine",
             "native", "--audio", "mic", "--run-id", "abc", "--out", "/data/report.json"});
  REQUIRE(args.enabled);
  REQUIRE(args.error.empty());
  REQUIRE(args.options.frames == 90U);
  REQUIRE(args.options.seconds == 2.5);
  REQUIRE(args.options.hold_seconds == 1.0);
  REQUIRE(args.options.engine == "native");
  REQUIRE(args.options.audio == "mic");
  REQUIRE(args.options.run_id == "abc");
  REQUIRE(args.options.out_path == "/data/report.json");
}

TEST_CASE("selftest args accept auto, projectm, and native engines", "[android][selftest]") {
  for (const char* engine : {"auto", "projectm", "native"}) {
    const SelftestArgs args =
        parse({"--selftest", "--out", "/data/report.json", "--engine", engine});
    REQUIRE(args.enabled);
    REQUIRE(args.error.empty());
    REQUIRE(args.options.engine == engine);
  }
}

TEST_CASE("selftest args reject what an unattended run cannot do", "[android][selftest]") {
  const std::array<std::vector<const char*>, 8> bad{{
      {"--selftest", "--out", "o", "--frames", "10"},
      {"--selftest", "--out", "o", "--frames", "-90"},
      {"--selftest", "--out", "o", "--seconds", "1e9"},
      {"--selftest", "--out", "o", "--engine", "vulkan"},
      {"--selftest", "--out", "o", "--audio", "playback"},
      {"--selftest", "--out", "o", "--bogus", "1"},
      {"--selftest", "--out"},
      {"--selftest"},
  }};
  for (const std::vector<const char*>& argv : bad) {
    const SelftestArgs args = parse(argv);
    REQUIRE(args.enabled);
    REQUIRE_FALSE(args.error.empty());
  }
}

TEST_CASE("a healthy run shows and hides the overlay and passes", "[android][selftest]") {
  Selftest test(short_run());
  DesktopController controller(true);
  drive(test, controller, 40, 200);

  REQUIRE(test.frames() == 180U);
  REQUIRE_FALSE(controller.state().overlay_visible());
  REQUIRE(test.failures().empty());
  const std::string json = test.json({});
  REQUIRE(contains(json, "\"status\": \"pass\""));
  REQUIRE(contains(json, "\"run_id\": \"r1\""));
  REQUIRE(contains(json, "\"fps\": 60.000"));
  REQUIRE(contains(json, "\"dropped_frames\": 0"));
  REQUIRE(contains(json, "\"non_black_samples\": 5"));
}

TEST_CASE("black and frozen output fail the run", "[android][selftest]") {
  Selftest black(short_run());
  DesktopController first(true);
  drive(black, first, 0, 8);
  // The samples at frames 30 to 90 follow the scripted visual change within a second.
  REQUIRE(black.failures().front() == "all-black frames: 2 of 5 samples, first at frame 120");

  Selftest frozen(short_run());
  DesktopController second(true);
  drive(frozen, second, 90, 90);
  REQUIRE(contains(frozen.failures().front(), "frozen output"));
}

TEST_CASE("an aborted run reports its error and why it is short", "[android][selftest]") {
  const Selftest test(short_run());
  const std::vector<std::string> failures = test.failures("frame failed: \"boom\"");
  REQUIRE(failures.size() == 3U);
  REQUIRE(contains(test.json({}, "frame failed: \"boom\""), "frame failed: \\\"boom\\\""));
}

TEST_CASE("slow frames count the refreshes they missed", "[android][selftest]") {
  Selftest test(short_run());
  for (std::uint32_t i = 0; i < Selftest::kWarmupFrames; ++i) {
    test.add_frame(1.0, 1.0, false); // Warmup stalls are not measured.
  }
  test.add_frame(kFrame, 1.0, false);
  test.add_frame(3.0 * kFrame, 1.0, false);
  REQUIRE(contains(test.json({}), "\"dropped_frames\": 2"));
  REQUIRE(contains(test.json({}), "\"p99\": 50.000"));
  REQUIRE(contains(test.json({}), "\"hidden_frames\": 32, \"dropped_frames\": 0"));

  // Frames with the overlay shown are also judged on their own.
  test.add_frame(4.0 * kFrame, 1.0, true);
  REQUIRE(contains(test.json({}), "\"dropped_frames\": 5"));
  REQUIRE(contains(test.json({}), "\"hidden_frames\": 32, \"dropped_frames\": 3, "
                                  "\"frame_ms\": {\"p50\": 66.667"));
}

TEST_CASE("a slow frame is blamed on the event whose measured work filled it",
          "[android][selftest]") {
  using hosts::android::attribute_frame;
  using hosts::android::FrameEvent;
  using hosts::android::FrameWork;
  const auto bit = [](FrameEvent event) { return 1U << static_cast<unsigned>(event); };
  const FrameWork idle;

  CHECK(attribute_frame(idle, idle, 35.0).events == 0U);
  CHECK_FALSE(attribute_frame(idle, idle, 35.0).cause.has_value());

  FrameWork load{.input_ms = 0.5, .load_ms = 25.0, .overlay_ms = 1.0, .preset_loads = 1};
  load.screen = ui::UiScreen::Controls;
  auto found = attribute_frame(load, idle, 35.0);
  CHECK(found.events == (bit(FrameEvent::PresetLoad) | bit(FrameEvent::ScreenChange)));
  CHECK(found.cause == FrameEvent::PresetLoad);

  // The same load is an engine switch when it changed the engine, and only then.
  load.engine_switches = 1;
  found = attribute_frame(load, idle, 35.0);
  CHECK(found.events == (bit(FrameEvent::EngineSwitch) | bit(FrameEvent::ScreenChange)));
  CHECK(found.cause == FrameEvent::EngineSwitch);
  CHECK(attribute_frame(load, load, 35.0).cause == FrameEvent::PresetLoad);

  // Events that took 2 ms do not explain a 35 ms frame.
  load.load_ms = 2.0;
  found = attribute_frame(load, idle, 35.0);
  CHECK(found.events != 0U);
  CHECK_FALSE(found.cause.has_value());

  CHECK(attribute_frame({.input_ms = 8.0, .overlay_ms = 12.0, .screen = ui::UiScreen::Mood}, idle,
                        35.0)
            .cause == FrameEvent::ScreenChange);
  CHECK(attribute_frame({.upload_ms = 20.0, .image_uploads = 1}, idle, 35.0).cause ==
        FrameEvent::Thumbnail);
  CHECK(attribute_frame({.images_decoded = 1}, idle, 35.0).events == bit(FrameEvent::Thumbnail));
  CHECK(attribute_frame({.engine_ms = 20.0, .scale = 0.75}, idle, 35.0).cause ==
        FrameEvent::ScaleChange);
  CHECK(attribute_frame({.probe_ms = 20.0}, idle, 35.0).cause == FrameEvent::PixelProbe);
  // A slow engine frame or swap without an event has no cause; the report shows its times.
  CHECK(attribute_frame({.swap_ms = 30.0, .engine_ms = 20.0}, idle, 35.0).events == 0U);
}

TEST_CASE("the report details the slowest frames and splits the dropped ones by cause",
          "[android][selftest]") {
  using hosts::android::FrameWork;
  Selftest test(short_run());
  const FrameWork load{.cpu_ms = 45.0, .load_ms = 40.0, .preset_loads = 1};
  for (std::uint32_t i = 0; i < Selftest::kWarmupFrames; ++i) {
    test.add_frame(1.0, 1.0, false, load); // Warmup stalls are not measured.
  }
  REQUIRE(contains(test.json({}), "\"slowest\": []"));
  for (std::size_t i = 0; i < 2 * Selftest::kSlowFrames; ++i) {
    test.add_frame(kFrame, 1.0, false);
  }
  test.add_frame(3.0 * kFrame, 1.0, false, load);
  test.add_frame(2.0 * kFrame, 1.0, false, {.swap_ms = 30.0});

  const std::string json = test.json({});
  CHECK(contains(json, "\"dropped_frames\": 3"));
  CHECK(contains(json, "{\"engine_switch\": 0, \"preset_load\": 2, \"screen_change\": 0, "
                       "\"thumbnail\": 0, \"scale_change\": 0, \"pixel_probe\": 0, \"none\": 1}"));
  // Slowest first, and the frame after the load names it although it did nothing itself.
  const auto first = json.find("\"frame_ms\": 50.000, \"render_ms\": 1.000, \"cause\": "
                               "\"preset_load\", \"events\": [\"preset_load\"], "
                               "\"previous_events\": []");
  const auto second = json.find("\"frame_ms\": 33.333, \"render_ms\": 1.000, \"cause\": \"none\", "
                                "\"events\": [], \"previous_events\": [\"preset_load\"]");
  REQUIRE(first != std::string::npos);
  REQUIRE(second != std::string::npos);
  CHECK(first < second);
  std::size_t listed = 0;
  for (auto at = json.find("{\"frame\": "); at != std::string::npos;
       at = json.find("{\"frame\": ", at + 1)) {
    ++listed;
  }
  CHECK(listed == Selftest::kSlowFrames);
}

TEST_CASE("the script picks Spectrum bars and leaves it, and the engine switches are reported",
          "[android][selftest]") {
  std::vector<core::PresetMetadata> presets{
      {.id = "a", .name = "A", .path = "a.milk", .tier = core::PresetTier::TvSafe},
      {.id = "b", .name = "B", .path = "b.milk", .tier = core::PresetTier::TvSafe}};
  presets.push_back(hosts::desktop::spectrum_bars_preset());
  hosts::desktop::BuiltinPresetRepository repository(std::move(presets));
  contract::NullVisualizerEngine engine;
  app::Director director(nullptr, &engine, &repository);
  REQUIRE(director.select_preset("a"));
  DesktopController controller(true);
  controller.bind_director(&director);

  Selftest test(short_run());
  std::vector<std::string> played;
  bool odd = false;
  while (!test.finished()) {
    test.before_frame(controller);
    if (played.empty() || played.back() != director.current_preset()->id) {
      played.push_back(director.current_preset()->id);
    }
    if (test.wants_pixel_sample()) {
      test.add_pixel_sample(solid(odd ? 40 : 200));
      odd = !odd;
    }
    controller.tick(kFrame);
    test.add_frame(kFrame, 4.0, controller.state().overlay_visible());
  }
  const auto bars = std::find(played.begin(), played.end(), hosts::desktop::kSpectrumBarsId);
  REQUIRE(bars != played.end());
  CHECK(played.back() != hosts::desktop::kSpectrumBarsId);
  CHECK(test.failures().empty());

  hosts::android::SelftestDevice device;
  device.engine = "projectm";
  device.engine_switches = 2U;
  const std::string json = test.json(device);
  REQUIRE(contains(json, "\"engine\": \"projectm\""));
  REQUIRE(contains(json, "\"engine_switches\": 2"));
}

TEST_CASE("audio counters separate underruns, silence, and signal", "[android][selftest]") {
  Selftest test(short_run());
  test.add_audio({}, 2);
  const std::array<float, 4> samples{0.0F, 0.0F, 0.5F, -0.5F};
  test.add_audio(samples, 2);
  const std::string json = test.json({});
  REQUIRE(contains(json, "\"underruns\": 1"));
  REQUIRE(contains(json, "\"nonzero_frame_ratio\": 0.500"));
  REQUIRE(contains(json, "\"peak\": 0.500"));
  REQUIRE(contains(json, "\"rms\": 0.354"));
}

TEST_CASE("the script walks every screen a person opens most and times each one",
          "[android][selftest]") {
  Selftest test(short_run());
  DesktopController controller(true);
  std::vector<spectrae::ui::UiScreen> seen;
  bool odd = false;
  while (!test.finished()) {
    test.before_frame(controller);
    if (seen.empty() || seen.back() != controller.state().screen) {
      seen.push_back(controller.state().screen);
    }
    if (test.wants_pixel_sample()) {
      test.add_pixel_sample(solid(odd ? 40 : 200));
      odd = !odd;
    }
    controller.tick(kFrame);
    test.add_frame(kFrame, 4.0, controller.state().overlay_visible());
  }

  using spectrae::ui::UiScreen;
  REQUIRE(seen == std::vector{UiScreen::None, UiScreen::Controls, UiScreen::Mood,
                              UiScreen::Settings, UiScreen::Controls, UiScreen::Library,
                              UiScreen::Controls, UiScreen::None});
  REQUIRE(test.failures().empty());
  const std::string json = test.json({});
  // 180 frames: the script steps at 1/6, 1/4, 1/3, 5/12, 1/2, 7/12, and 2/3 of them.
  REQUIRE(contains(json, "\"screens\": {\"visual\": {\"frames\": 60, \"dropped_frames\": 0, "
                         "\"frame_ms\": {\"p50\": 16.667"));
  REQUIRE(contains(json, "\"controls\": {\"frames\": 45, "));
  REQUIRE(contains(json, "\"mood\": {\"frames\": 15, "));
  REQUIRE(contains(json, "\"settings\": {\"frames\": 15, "));
  REQUIRE(contains(json, "\"library\": {\"frames\": 15, "));
}

TEST_CASE("a finished run that never reached a scripted screen fails", "[android][selftest]") {
  Selftest test(short_run());
  for (int i = 0; i < 180; ++i) {
    test.add_frame(kFrame, 1.0, i % 2 == 0); // Overlay shown and hidden, but no script ran.
  }
  test.add_pixel_sample(solid(40));
  test.add_pixel_sample(solid(200));
  const std::vector<std::string> failures = test.failures();
  REQUIRE(failures.size() == 1U);
  REQUIRE(failures.front() == "screens never shown: controls, mood, settings, library");
}

TEST_CASE("a dark start right after a scripted visual change does not fail the run",
          "[android][selftest]") {
  const auto run = [](std::uint64_t black_frame) {
    Selftest test(short_run());
    DesktopController controller(true);
    bool odd = false;
    while (!test.finished()) {
      test.before_frame(controller);
      if (test.wants_pixel_sample()) {
        test.add_pixel_sample(solid(test.frames() == black_frame ? 0 : (odd ? 40 : 200)));
        odd = !odd;
      }
      controller.tick(kFrame);
      test.add_frame(kFrame, 4.0, controller.state().overlay_visible());
    }
    return test;
  };
  // The script changes the visual at frame 30; the sample at frame 60 is 0.5 s later.
  const Selftest settling = run(60);
  CHECK(settling.failures().empty());
  CHECK(contains(settling.json({}), "\"settling_black_samples\": 1"));

  const Selftest late = run(120);
  REQUIRE_FALSE(late.failures().empty());
  CHECK(late.failures().front() == "all-black frames: 1 of 5 samples, first at frame 120");
}
