#include "adapters/engine_projectm/projectm_engine.hpp"
#include "adapters/render_gl/image_buffer.hpp"
#include "adapters/render_gl/offscreen_framebuffer.hpp"
#include "contract/visualizer_engine_contract.hpp"
#include "core/clock.hpp"
#include "core/wav.hpp"

#if defined(_WIN32)
#include "gl_window.hpp"
#include "sdl_session.hpp"
#else
#include "adapters/render_gl/headless_egl.hpp"
#endif

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <future>
#include <limits>
#include <mutex>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if !defined(_WIN32)
#include <sys/stat.h>
#endif

namespace spectrae {
namespace {

using adapters::engine_projectm::ProjectMConfig;
using adapters::engine_projectm::ProjectMEngine;
using adapters::render_gl::ImageBuffer;
using adapters::render_gl::OffscreenFramebuffer;

constexpr std::uint32_t kWidth = 160;
constexpr std::uint32_t kHeight = 90;
constexpr std::uint32_t kRate = 48000;
constexpr std::size_t kSamplesPerFrame = kRate / 60 * 2; // One 60 FPS frame of stereo PCM.
constexpr std::size_t kFrames = 60;

const std::string kBassPulse = SPECTRAE_FIXTURES_DIR "/presets/spectrae_bass_pulse.milk";
const std::string kShaderGlow = SPECTRAE_FIXTURES_DIR "/presets/spectrae_shader_glow.milk";
const std::string kBassBorder = SPECTRAE_FIXTURES_DIR "/presets/spectrae_bass_border.milk";
const std::string kFpsBorder = SPECTRAE_FIXTURES_DIR "/presets/spectrae_fps_border.milk";
const std::string kNoiseLayers = SPECTRAE_FIXTURES_DIR "/presets/spectrae_noise_layers.milk";
const std::string kTrail = SPECTRAE_FIXTURES_DIR "/presets/spectrae_trail.milk";

// Makes the shared GL context current. Skips the test on Windows machines without OpenGL 3.3, such
// as GitHub's runners; there the tests that need no context still prove that the DLL loads.
void require_gl() {
#if defined(_WIN32)
  static hosts::desktop::SdlSession sdl;
  static std::optional<hosts::desktop::GlWindow> window;
  if (!window) {
    try {
      window.emplace(64, 64, SDL_WINDOW_HIDDEN);
    } catch (const hosts::desktop::GlUnavailable& e) {
      SKIP(e.what());
    }
  }
#else
  static adapters::render_gl::HeadlessEglContext ctx;
  ctx.make_current();
#endif
}

ports::PresetRef preset(const std::string& path) {
  return {path, path};
}

struct ScopedTempFile {
  std::filesystem::path path;
  explicit ScopedTempFile(const char* name) : path(std::filesystem::temp_directory_path() / name) {}
  ~ScopedTempFile() {
    std::error_code ec;
    std::filesystem::remove(path, ec);
  }
  ScopedTempFile(const ScopedTempFile&) = delete;
  ScopedTempFile& operator=(const ScopedTempFile&) = delete;
};

struct Run {
  std::vector<ImageBuffer> frames;

  [[nodiscard]] double motion() const {
    double sum = 0.0;
    for (std::size_t i = 1; i < frames.size(); ++i) {
      sum += mean_abs_diff(frames[i - 1], frames[i]);
    }
    return sum / static_cast<double>(frames.size() - 1);
  }
};

// Feeds `wav` one video frame at a time into a fresh engine and reads back every frame.
Run render_run(const core::WavData& wav, const std::string& preset_path = kBassPulse,
               ProjectMConfig config = {}, std::optional<int> bass_reaction = std::nullopt) {
  require_gl();
  OffscreenFramebuffer fbo(kWidth, kHeight);
  ProjectMEngine engine(std::move(config));
  if (bass_reaction) {
    engine.set_bass_reaction_percent(*bass_reaction);
  }
  REQUIRE(engine.load_preset(preset(preset_path), {}));
  core::FixedStepClock clock;
  const std::span<const float> pcm(wav.samples);
  Run run;
  for (std::size_t i = 0; i < kFrames; ++i) {
    engine.submit_audio({pcm.subspan(i * kSamplesPerFrame, kSamplesPerFrame), kRate, 2});
    engine.render_frame(clock.advance(), fbo.target());
    run.frames.push_back(fbo.read_pixels());
  }
  return run;
}

TEST_CASE("ProjectMEngine reports its capabilities", "[projectm]") {
  ProjectMEngine engine;
  const ports::EngineCapabilities caps = engine.capabilities();
  CHECK(caps.name == "projectm");
  CHECK(caps.supports_milkdrop_presets);
  CHECK(caps.supports_mesh_size);
}

TEST_CASE("ProjectMEngine satisfies the IVisualizerEngine contract", "[projectm][contract]") {
  require_gl();
  OffscreenFramebuffer fbo(kWidth, kHeight);
  ProjectMEngine engine;
  contract::run_visualizer_engine_contract(engine, preset(kBassPulse),
                                           preset(SPECTRAE_FIXTURES_DIR "/presets/missing.milk"),
                                           fbo.target());
}

TEST_CASE("ProjectMEngine loads .milk presets and rejects missing ones", "[projectm]") {
  require_gl();
  ProjectMEngine engine;
  CHECK_FALSE(engine.load_preset(preset(""), {}));
  CHECK_FALSE(engine.load_preset(preset(SPECTRAE_FIXTURES_DIR "/presets/missing.milk"), {}));
  CHECK_FALSE(engine.load_preset(preset(SPECTRAE_FIXTURES_DIR "/presets"), {}));
  CHECK_FALSE(engine.load_preset(preset(SPECTRAE_FIXTURES_DIR "/presets/README.md"), {}));
  CHECK(engine.load_preset(preset(kBassPulse), {}));
  CHECK(engine.load_preset(preset(kShaderGlow), {0.5}));
}

// Anyone can import a preset, so shader identifiers may exceed HLSLTokenizer's fixed 256-byte
// buffer (which used to overflow without bounds checking).
TEST_CASE("ProjectMEngine survives overlong identifiers in shaders", "[projectm][prepare]") {
  require_gl();
  const std::string name(20'000, 'n');
  const ScopedTempFile file("spectrae_overlong_shader.milk");
  const std::filesystem::path& path = file.path;
  const std::string body = "`shader_body {\n";
  for (const std::string& code : {
           "warp_1=" + body + "warp_2=`float " + name + " = 0.5; ret = " + name + "; }\n",
           "comp_1=" + body + "comp_2=`float " + name + " = 0.5; ret = " + name + "; }\n",
           "comp_1=`#define " + name + " " + name + "\ncomp_2=" + body + "comp_3=`ret = 0.5; }\n",
       }) {
    INFO(code.substr(0, 40));
    {
      std::ofstream out(path, std::ios::binary | std::ios::trunc);
      out << "MILKDROP_PRESET_VERSION=201\nPSVERSION_WARP=2\nPSVERSION_COMP=2\n"
             "[preset00]\nfWaveAlpha=1.0\n"
          << code;
    }
    const Run plain = render_run(core::generate_sine({kRate, 2, 1.0}, 110.0), path.string());
    CHECK_FALSE(plain.frames.back().is_all_black());

    // Also exercise background preparation of the same overlong shader.
    std::promise<bool> done;
    ProjectMConfig config;
    config.on_prepare_done = [&](std::string_view p, bool ready) {
      if (p == path.string()) {
        done.set_value(ready);
      }
    };
    ProjectMEngine engine(std::move(config));
    REQUIRE(engine.load_preset(preset(kBassPulse), {}));
    engine.prepare_preset(preset(path.string()));
    auto fut = done.get_future();
    REQUIRE(fut.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
    CHECK(fut.get());
    REQUIRE(engine.load_preset(preset(path.string()), {}));
  }
}

// Disabled shader blocks (e.g. MilkDrop 1.x or PSVERSION_*=0) must not be translated during
// preparation either.
TEST_CASE("ProjectMEngine skips disabled shader blocks during preparation", "[projectm][prepare]") {
  require_gl();
  const std::string overlong(20'000, 'x');
  const ScopedTempFile file("spectrae_disabled_shaders.milk");
  const std::filesystem::path& path = file.path;
  for (const char* header : {
           "MILKDROP_PRESET_VERSION=100\n",
           "MILKDROP_PRESET_VERSION=200\nPSVERSION=0\n",
           "MILKDROP_PRESET_VERSION=201\nPSVERSION_WARP=0\nPSVERSION_COMP=0\n",
       }) {
    INFO(header);
    {
      std::ofstream out(path, std::ios::binary | std::ios::trunc);
      out << header << "[preset00]\nfWaveAlpha=1.0\n"
          << "warp_1=`shader_body { float " << overlong << " = 1; }\n"
          << "comp_1=`shader_body { float " << overlong << " = 1; }\n";
    }
    const core::WavData tone = core::generate_sine({kRate, 2, 0.5}, 110.0);
    const auto render_one = [&](bool use_prepare) {
      OffscreenFramebuffer fbo(kWidth, kHeight);
      std::promise<bool> done;
      ProjectMConfig config;
      if (use_prepare) {
        config.on_prepare_done = [&](std::string_view p, bool ready) {
          if (p == path.string()) {
            done.set_value(ready);
          }
        };
      }
      ProjectMEngine engine(std::move(config));
      REQUIRE(engine.load_preset(preset(kBassPulse), {}));
      if (use_prepare) {
        engine.prepare_preset(preset(path.string()));
        auto fut = done.get_future();
        REQUIRE(fut.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
        REQUIRE(fut.get());
      }
      REQUIRE(engine.load_preset(preset(path.string()), {}));
      engine.submit_audio({std::span(tone.samples).first(kSamplesPerFrame), kRate, 2});
      engine.render_frame({1.0 / 60.0, 1.0 / 60.0, 1}, fbo.target());
      return fbo.read_pixels();
    };
    const ImageBuffer plain = render_one(false);
    const ImageBuffer prepared = render_one(true);
    CHECK_FALSE(plain.is_all_black());
    CHECK(prepared.rgba == plain.rgba);
  }
}

TEST_CASE("ProjectMEngine renders presets as non-black, non-flat frames", "[projectm]") {
  for (const std::string& path : {kBassPulse, kShaderGlow}) {
    INFO("preset: " << path);
    const Run run = render_run(core::generate_sine({kRate, 2, 1.0}, 110.0), path);
    const ImageBuffer& last = run.frames.back();
    CHECK_FALSE(last.is_all_black());
    CHECK(last.has_nonzero_variance());
  }
}

// The director submits a tick's audio before the preset load that creates libprojectM. Dropping it
// left the first frame after an engine switch with a silent waveform, which can be all black.
TEST_CASE("ProjectMEngine renders audio submitted before its first preset load", "[projectm]") {
  require_gl();
  OffscreenFramebuffer fbo(kWidth, kHeight);
  const core::WavData tone = core::generate_sine({kRate, 2, 0.5}, 110.0);
  const std::span<const float> pcm = std::span(tone.samples).first(kSamplesPerFrame);
  const core::FrameTime time{251.0 / 60.0, 1.0 / 60.0, 251};
  const auto first_frame = [&](bool audio_first) {
    ProjectMEngine engine;
    if (audio_first) {
      engine.submit_audio({pcm, kRate, 2});
    }
    REQUIRE(engine.load_preset(preset(kBassPulse), {}));
    if (!audio_first) {
      engine.submit_audio({pcm, kRate, 2});
    }
    engine.render_frame(time, fbo.target());
    return fbo.read_pixels();
  };
  const ImageBuffer early = first_frame(true);
  CHECK_FALSE(early.is_all_black());
  const bool same_as_audio_after_load = early.rgba == first_frame(false).rgba;
  CHECK(same_as_audio_after_load);
}

TEST_CASE("ProjectMEngine output is bit-exact for identical input", "[projectm]") {
  const core::WavData clicks = core::generate_click_track({kRate, 2, 1.0}, 120.0);
  for (const std::string& path : {kBassPulse, kShaderGlow}) {
    INFO("preset: " << path);
    const Run first = render_run(clicks, path);
    const Run second = render_run(clicks, path);
    REQUIRE(first.frames.size() == second.frames.size());
    for (std::size_t i = 0; i < first.frames.size(); ++i) {
      INFO("frame " << i);
      REQUIRE(first.frames[i].rgba == second.frames[i].rgba);
    }
  }
}

TEST_CASE("ProjectMEngine cross-fades deterministically", "[projectm]") {
  const core::WavData clicks = core::generate_click_track({kRate, 2, 1.0}, 120.0);
  auto run = [&] {
    require_gl();
    OffscreenFramebuffer fbo(kWidth, kHeight);
    ProjectMEngine engine;
    REQUIRE(engine.load_preset(preset(kBassPulse), {}));
    core::FixedStepClock clock;
    std::vector<ImageBuffer> frames;
    for (std::size_t i = 0; i < kFrames; ++i) {
      if (i == 10) {
        REQUIRE(engine.load_preset(preset(kShaderGlow), {0.5}));
      }
      engine.submit_audio(
          {std::span(clicks.samples).subspan(i * kSamplesPerFrame, kSamplesPerFrame), kRate, 2});
      engine.render_frame(clock.advance(), fbo.target());
      frames.push_back(fbo.read_pixels());
    }
    return frames;
  };
  const std::vector<ImageBuffer> first = run();
  const std::vector<ImageBuffer> second = run();
  for (std::size_t i = 0; i < first.size(); ++i) {
    INFO("frame " << i);
    REQUIRE(first[i].rgba == second[i].rgba);
  }
}

// What plays must not depend on whether, or when, the background worker prepared the preset.
TEST_CASE("ProjectMEngine draws the same picture across ready, late, and replaced hints",
          "[projectm][prepare]") {
  require_gl();
  const core::WavData clicks = core::generate_click_track({kRate, 2, 1.0}, 120.0);
  const ScopedTempFile broken_file("spectrae_broken_shader.milk");
  const std::filesystem::path& broken_shader = broken_file.path;
  {
    std::ofstream out(broken_shader, std::ios::binary | std::ios::trunc);
    out << "MILKDROP_PRESET_VERSION=201\nPSVERSION_WARP=2\n"
           "PSVERSION_COMP=2\n[preset00]\nfWaveAlpha=1.0\n"
           "warp_1=`shader_body\nwarp_2=`{ ret = undefined(uv; }\n"
           "comp_1=`no body here\n";
  }
  const std::array<std::string, 5> playlist{kNoiseLayers, kShaderGlow, broken_shader.string(),
                                            kBassPulse, kNoiseLayers};

  struct WorkerControl {
    std::mutex mutex;
    std::condition_variable cv;
    bool block_next = false;
    bool released = false;
    std::string started_path;
    std::vector<std::string> all_started;
    std::vector<std::pair<std::string, bool>> all_done;

    void arm_gate() {
      std::scoped_lock lock(mutex);
      block_next = true;
      released = false;
      started_path.clear();
    }

    void wait_started(const std::string& expected) {
      std::unique_lock lock(mutex);
      REQUIRE(cv.wait_for(lock, std::chrono::seconds(5), [&] { return started_path == expected; }));
    }

    void open_gate() {
      {
        std::scoped_lock lock(mutex);
        released = true;
      }
      cv.notify_all();
    }

    void wait_done_count(std::size_t count) {
      std::unique_lock lock(mutex);
      REQUIRE(cv.wait_for(lock, std::chrono::seconds(5), [&] { return all_done.size() >= count; }));
    }
  };

  enum class Hint : std::uint8_t { None, Ready, Late, Replaced, Wrong };
  const auto run = [&](Hint hint) {
    OffscreenFramebuffer fbo(kWidth, kHeight);
    WorkerControl ctrl;
    ProjectMConfig config;
    config.on_prepare_start = [&](std::string_view p) {
      std::unique_lock lock(ctrl.mutex);
      ctrl.all_started.emplace_back(p);
      if (ctrl.block_next) {
        ctrl.block_next = false;
        ctrl.started_path = std::string(p);
        ctrl.cv.notify_all();
        ctrl.cv.wait(lock, [&] { return ctrl.released; });
      }
    };
    config.on_prepare_done = [&](std::string_view p, bool ready) {
      std::scoped_lock lock(ctrl.mutex);
      ctrl.all_done.emplace_back(std::string(p), ready);
      ctrl.cv.notify_all();
    };
    ProjectMEngine engine(std::move(config));
    REQUIRE(engine.load_preset(preset(kTrail), {}));
    core::FixedStepClock clock;
    std::vector<ImageBuffer> frames;
    std::size_t i = 0;
    for (const std::string& next : playlist) {
      std::size_t done_before = 0;
      {
        std::scoped_lock lock(ctrl.mutex);
        done_before = ctrl.all_done.size();
      }
      if (hint == Hint::Ready) {
        engine.prepare_preset(preset(next));
        ctrl.wait_done_count(done_before + 1U);
        std::scoped_lock lock(ctrl.mutex);
        REQUIRE(ctrl.all_done.back() == std::pair<std::string, bool>{next, true});
      } else if (hint == Hint::Wrong) {
        // Give the driver four frames to link a different preset's shaders before the switch.
        engine.prepare_preset({}); // Clear any identical unused hint from the last switch.
        engine.prepare_preset(preset(next == kShaderGlow ? kNoiseLayers : kShaderGlow));
        ctrl.wait_done_count(done_before + 1U);
      } else if (hint == Hint::Replaced) {
        // Block the worker on kBassBorder, queue kTrail then `next`, then release.
        // kTrail must be superseded before starting and `next` must become ready.
        const std::size_t started_before = [&] {
          std::scoped_lock lock(ctrl.mutex);
          return ctrl.all_started.size();
        }();
        ctrl.arm_gate();
        engine.prepare_preset(preset(kBassBorder));
        ctrl.wait_started(kBassBorder);
        engine.prepare_preset(preset(kTrail));
        engine.prepare_preset(preset(next));
        ctrl.open_gate();
        ctrl.wait_done_count(done_before + 2U);
        std::scoped_lock lock(ctrl.mutex);
        REQUIRE(ctrl.all_done[done_before] == std::pair<std::string, bool>{kBassBorder, false});
        REQUIRE(ctrl.all_done[done_before + 1U] == std::pair<std::string, bool>{next, true});
        // kTrail was overwritten in the single pending slot and never started.
        CHECK(ctrl.all_started.size() == started_before + 2U);
      }
      for (int frame = 0; frame < 4; ++frame, ++i) {
        engine.submit_audio(
            {std::span(clicks.samples).subspan(i * kSamplesPerFrame, kSamplesPerFrame), kRate, 2});
        engine.render_frame(clock.advance(), fbo.target());
        frames.push_back(fbo.read_pixels());
      }
      if (hint == Hint::Late) {
        // Hold the worker in flight across load_preset(), proving load never waits.
        ctrl.arm_gate();
        engine.prepare_preset(preset(next));
        ctrl.wait_started(next);
        REQUIRE(engine.load_preset(preset(next), {0.1}));
        ctrl.open_gate();
        ctrl.wait_done_count(done_before + 1U);
      } else {
        REQUIRE(engine.load_preset(preset(next), {0.1}));
      }
    }
    engine.render_frame(clock.advance(), fbo.target());
    frames.push_back(fbo.read_pixels());
    return frames;
  };
  const std::vector<ImageBuffer> plain = run(Hint::None);
  for (const Hint hint : {Hint::Ready, Hint::Late, Hint::Replaced, Hint::Wrong}) {
    INFO("hint " << static_cast<int>(hint));
    const std::vector<ImageBuffer> prepared = run(hint);
    REQUIRE(prepared.size() == plain.size());
    for (std::size_t i = 0; i < plain.size(); ++i) {
      INFO("frame " << i);
      REQUIRE(prepared[i].rgba == plain[i].rgba);
    }
  }
}

TEST_CASE("ProjectMEngine rejects prepared presets that cannot load", "[projectm][prepare]") {
  require_gl();
  OffscreenFramebuffer fbo(kWidth, kHeight);
  std::vector<std::string> errors;
  std::mutex done_mutex;
  std::condition_variable done_cv;
  std::size_t done_count = 0;
  ProjectMConfig config;
  config.on_preset_error = [&errors](std::string_view path, std::string_view /*reason*/) {
    errors.emplace_back(path);
  };
  config.on_prepare_done = [&](std::string_view /*path*/, bool /*ready*/) {
    std::scoped_lock lock(done_mutex);
    ++done_count;
    done_cv.notify_all();
  };
  ProjectMEngine engine(std::move(config));
  engine.prepare_preset(preset(kShaderGlow)); // Nothing exists yet that could prepare it.
  REQUIRE(engine.load_preset(preset(kBassPulse), {}));
  // Missing file and directory are rejected without spawning worker work; README.md is a regular
  // file that fails parsing on the worker and reports its error only when loaded.
  const std::string readme = std::string(SPECTRAE_FIXTURES_DIR) + "/presets/README.md";
  engine.prepare_preset(preset(readme));
  {
    std::unique_lock lock(done_mutex);
    REQUIRE(done_cv.wait_for(lock, std::chrono::seconds(5), [&] { return done_count == 1U; }));
  }
  CHECK(errors.empty());
  CHECK_FALSE(engine.load_preset(preset(readme), {}));
  CHECK(errors == std::vector<std::string>{readme});
  errors.clear();

  for (const char* file : {"/presets/missing.milk", "/presets"}) {
    const std::string path = std::string(SPECTRAE_FIXTURES_DIR) + file;
    INFO(path);
    engine.prepare_preset(preset(path));
    CHECK(errors.empty());
    CHECK_FALSE(engine.load_preset(preset(path), {}));
    CHECK(errors == std::vector<std::string>{path});
    errors.clear();
  }
  const core::WavData tone = core::generate_sine({kRate, 2, 0.5}, 110.0);
  engine.submit_audio({std::span(tone.samples).first(kSamplesPerFrame), kRate, 2});
  engine.render_frame({1.0, 1.0 / 60.0, 60}, fbo.target());
  CHECK_FALSE(fbo.read_pixels().is_all_black()); // The preset from before still plays.
}

TEST_CASE("ProjectMEngine teardown does not block on in-flight preparation",
          "[projectm][prepare]") {
  require_gl();
  std::promise<void> started;
  std::promise<void> release;
  std::promise<bool> done;
  std::shared_future<void> release_fut = release.get_future().share();

  {
    ProjectMConfig config;
    config.on_prepare_start = [&](std::string_view /*path*/) {
      started.set_value();
      release_fut.wait();
    };
    config.on_prepare_done = [&](std::string_view /*path*/, bool ready) { done.set_value(ready); };
    auto engine = std::make_unique<ProjectMEngine>(std::move(config));
    REQUIRE(engine->load_preset(preset(kBassPulse), {}));
    engine->prepare_preset(preset(kShaderGlow));
    REQUIRE(started.get_future().wait_for(std::chrono::seconds(5)) == std::future_status::ready);

    // Destroy the engine while the worker is still blocked on `release_fut`. If teardown waited
    // for the worker, this would deadlock.
    engine.reset();

    // A replacement engine (e.g. after GL-context recovery) can load and render immediately.
    OffscreenFramebuffer fbo(kWidth, kHeight);
    ProjectMEngine recovered;
    REQUIRE(recovered.load_preset(preset(kBassPulse), {}));
    const core::WavData tone = core::generate_sine({kRate, 2, 0.5}, 110.0);
    recovered.submit_audio({std::span(tone.samples).first(kSamplesPerFrame), kRate, 2});
    recovered.render_frame({1.0 / 60.0, 1.0 / 60.0, 1}, fbo.target());
    CHECK_FALSE(fbo.read_pixels().is_all_black());
  }

  release.set_value();
  auto done_fut = done.get_future();
  REQUIRE(done_fut.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
  CHECK_FALSE(done_fut.get()); // Discarded because the owning engine was destroyed.
}

TEST_CASE("ProjectMEngine discards stale prepared presets when the file changes",
          "[projectm][prepare]") {
  require_gl();
  const ScopedTempFile temp_file("spectrae_edited_hint.milk");
  const std::filesystem::path& temp = temp_file.path;

  const auto copy_file = [](const std::string& from, const std::filesystem::path& to) {
    std::ifstream in(from, std::ios::binary);
    REQUIRE(in.good());
    std::ofstream out(to, std::ios::binary | std::ios::trunc);
    REQUIRE(out.good());
    out << in.rdbuf();
  };

  const core::WavData tone = core::generate_sine({kRate, 2, 0.5}, 110.0);
  const auto render_single = [&](const std::string& path) {
    OffscreenFramebuffer fbo(kWidth, kHeight);
    ProjectMEngine engine;
    REQUIRE(engine.load_preset(preset(path), {}));
    engine.submit_audio({std::span(tone.samples).first(kSamplesPerFrame), kRate, 2});
    engine.render_frame({1.0 / 60.0, 1.0 / 60.0, 1}, fbo.target());
    return fbo.read_pixels();
  };
  const ImageBuffer expected_pulse = render_single(kBassPulse);
  const ImageBuffer expected_glow = render_single(kShaderGlow);
  REQUIRE(expected_pulse.rgba != expected_glow.rgba);

  std::mutex done_mutex;
  std::condition_variable done_cv;
  std::size_t done_count = 0;
  std::vector<std::string> errors;
  ProjectMConfig config;
  config.on_preset_error = [&](std::string_view p, std::string_view /*reason*/) {
    errors.emplace_back(p);
  };
  config.on_prepare_done = [&](std::string_view /*p*/, bool /*ready*/) {
    std::scoped_lock lock(done_mutex);
    ++done_count;
    done_cv.notify_all();
  };
  const auto wait_done = [&](std::size_t target) {
    std::unique_lock lock(done_mutex);
    REQUIRE(done_cv.wait_for(lock, std::chrono::seconds(5), [&] { return done_count >= target; }));
  };

  OffscreenFramebuffer fbo(kWidth, kHeight);
  ProjectMEngine engine(std::move(config));
  REQUIRE(engine.load_preset(preset(kTrail), {}));

  // 1. Valid file prepared, then replaced with a different preset before loading.
  copy_file(kBassPulse, temp);
  engine.prepare_preset(preset(temp.string()));
  wait_done(1U);
  copy_file(kShaderGlow, temp);
  REQUIRE(engine.load_preset(preset(temp.string()), {}));
  engine.submit_audio({std::span(tone.samples).first(kSamplesPerFrame), kRate, 2});
  engine.render_frame({1.0 / 60.0, 1.0 / 60.0, 1}, fbo.target());
  CHECK(fbo.read_pixels().rgba == expected_glow.rgba);

  // 2. Cached parse failure prepared, then replaced with a valid preset before loading.
  {
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    out << "not a valid preset\n";
  }
  engine.prepare_preset(preset(temp.string()));
  wait_done(2U);
  copy_file(kBassPulse, temp);
  REQUIRE(engine.load_preset(preset(temp.string()), {}));
  engine.submit_audio({std::span(tone.samples).first(kSamplesPerFrame), kRate, 2});
  engine.render_frame({2.0 / 60.0, 1.0 / 60.0, 2}, fbo.target());
  CHECK_FALSE(fbo.read_pixels().is_all_black());
  CHECK(errors.empty());

  // 3. Valid file prepared, then deleted before loading.
  engine.prepare_preset(preset(temp.string()));
  wait_done(3U);
  std::filesystem::remove(temp);
  CHECK_FALSE(engine.load_preset(preset(temp.string()), {}));
  CHECK(errors == std::vector<std::string>{temp.string()});
}

TEST_CASE("ProjectMEngine coalesces unchanged hints and clears on empty hint",
          "[projectm][prepare]") {
  require_gl();
  std::mutex mutex;
  std::condition_variable cv;
  std::size_t started = 0;
  std::size_t done = 0;
  ProjectMConfig config;
  config.on_prepare_start = [&](std::string_view /*p*/) {
    std::scoped_lock lock(mutex);
    ++started;
  };
  config.on_prepare_done = [&](std::string_view /*p*/, bool /*ready*/) {
    std::scoped_lock lock(mutex);
    ++done;
    cv.notify_all();
  };
  const auto wait_done = [&](std::size_t target) {
    std::unique_lock lock(mutex);
    REQUIRE(cv.wait_for(lock, std::chrono::seconds(5), [&] { return done >= target; }));
  };
  const auto started_count = [&] {
    std::scoped_lock lock(mutex);
    return started;
  };

  ProjectMEngine engine(std::move(config));
  REQUIRE(engine.load_preset(preset(kBassPulse), {}));

  // First hint runs once.
  engine.prepare_preset(preset(kShaderGlow));
  wait_done(1U);
  CHECK(started_count() == 1U);

  // Repeating the same unchanged hint must keep the ready result and not restart work.
  engine.prepare_preset(preset(kShaderGlow));
  CHECK(started_count() == 1U);

  // Clearing with an empty hint drops the ready result so a later hint prepares again.
  engine.prepare_preset({});
  engine.prepare_preset(preset(kShaderGlow));
  wait_done(2U);
  CHECK(started_count() == 2U);
}

TEST_CASE("ProjectMEngine contains exceptions thrown by on_preset_error", "[projectm][prepare]") {
  require_gl();
  OffscreenFramebuffer fbo(kWidth, kHeight);
  int calls = 0;
  ProjectMConfig config;
  config.on_preset_error = [&calls](std::string_view /*path*/, std::string_view /*reason*/) {
    ++calls;
    throw std::runtime_error("diagnostic hook failed");
  };
  ProjectMEngine engine(std::move(config));
  REQUIRE(engine.load_preset(preset(kBassPulse), {}));
  CHECK_FALSE(engine.load_preset(preset(SPECTRAE_FIXTURES_DIR "/presets/missing.milk"), {}));
  CHECK_FALSE(engine.load_preset(preset(SPECTRAE_FIXTURES_DIR "/presets/README.md"), {}));
  CHECK(calls == 2);
  const core::WavData tone = core::generate_sine({kRate, 2, 0.5}, 110.0);
  engine.submit_audio({std::span(tone.samples).first(kSamplesPerFrame), kRate, 2});
  engine.render_frame({1.0 / 60.0, 1.0 / 60.0, 1}, fbo.target());
  CHECK_FALSE(fbo.read_pixels().is_all_black());
}

#if !defined(_WIN32)
TEST_CASE("ProjectMEngine rejects a FIFO without blocking", "[projectm][prepare]") {
  require_gl();
  const ScopedTempFile fifo_file("spectrae_test_preset.fifo");
  const std::filesystem::path& fifo = fifo_file.path;
  std::error_code ec;
  std::filesystem::remove(fifo, ec);
  REQUIRE(::mkfifo(fifo.c_str(), 0600) == 0);

  std::vector<std::string> errors;
  ProjectMConfig config;
  config.on_preset_error = [&](std::string_view path, std::string_view /*reason*/) {
    errors.emplace_back(path);
  };
  ProjectMEngine engine(std::move(config));
  REQUIRE(engine.load_preset(preset(kBassPulse), {}));
  // Neither preparing nor loading a writer-less FIFO may block.
  engine.prepare_preset(preset(fifo.string()));
  CHECK_FALSE(engine.load_preset(preset(fifo.string()), {}));
  CHECK(errors == std::vector<std::string>{fifo.string()});
}
#endif

TEST_CASE("ProjectMEngine reacts to a click track far more than to silence", "[projectm][react]") {
  const Run silence = render_run(core::generate_silence({kRate, 2, 1.0}));
  const Run clicks = render_run(core::generate_click_track({kRate, 2, 1.0}, 120.0));
  INFO("motion silence=" << silence.motion() << " clicks=" << clicks.motion());
  INFO("last-frame diff=" << mean_abs_diff(silence.frames.back(), clicks.frames.back()));
  CHECK(clicks.motion() > 2.0 * silence.motion());
  CHECK(mean_abs_diff(silence.frames.back(), clicks.frames.back()) > 0.01);
}

TEST_CASE("ProjectMEngine applies mesh size before and after creation", "[projectm]") {
  require_gl();
  OffscreenFramebuffer fbo(kWidth, kHeight);
  const core::WavData tone = core::generate_sine({kRate, 2, 0.5}, 110.0);
  ProjectMEngine engine;
  engine.set_mesh_size(16, 12);
  REQUIRE(engine.load_preset(preset(kBassPulse), {}));
  core::FixedStepClock clock;
  for (std::size_t i = 0; i < 10; ++i) {
    if (i == 5) {
      engine.set_mesh_size(64, 48);
    }
    engine.submit_audio(
        {std::span(tone.samples).subspan(i * kSamplesPerFrame, kSamplesPerFrame), kRate, 2});
    engine.render_frame(clock.advance(), fbo.target());
  }
  CHECK_FALSE(fbo.read_pixels().is_all_black());
}

TEST_CASE("ProjectMEngine follows target resizes", "[projectm]") {
  require_gl();
  OffscreenFramebuffer fbo(kWidth, kHeight);
  ProjectMEngine engine;
  REQUIRE(engine.load_preset(preset(kBassPulse), {}));
  const core::WavData tone = core::generate_sine({kRate, 2, 0.5}, 110.0);
  core::FixedStepClock clock;
  for (std::size_t i = 0; i < 10; ++i) {
    if (i == 5) {
      CHECK_FALSE(fbo.read_pixels().is_all_black());
      fbo.resize(64, 64);
    }
    engine.submit_audio(
        {std::span(tone.samples).subspan(i * kSamplesPerFrame, kSamplesPerFrame), kRate, 2});
    engine.render_frame(clock.advance(), fbo.target());
  }
  const ImageBuffer image = fbo.read_pixels();
  CHECK(image.width == 64);
  CHECK_FALSE(image.is_all_black());
}

// libprojectM falls back to its wall clock for negative frame times, so invalid FrameTime values
// must clamp to 0 and leave the FPS alone. Wall-clock time would make the two runs differ.
TEST_CASE("ProjectMEngine clamps negative and non-finite frame times", "[projectm]") {
  constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
  constexpr double kInf = std::numeric_limits<double>::infinity();
  const core::WavData clicks = core::generate_click_track({kRate, 2, 1.0}, 120.0);
  auto run = [&](const std::vector<core::FrameTime>& times) {
    require_gl();
    OffscreenFramebuffer fbo(kWidth, kHeight);
    ProjectMEngine engine;
    REQUIRE(engine.load_preset(preset(kShaderGlow), {}));
    REQUIRE(engine.load_preset(preset(kBassPulse), {kNaN}));
    std::vector<ImageBuffer> frames;
    for (std::size_t i = 0; i < times.size(); ++i) {
      engine.submit_audio(
          {std::span(clicks.samples).subspan(i * kSamplesPerFrame, kSamplesPerFrame), kRate, 2});
      engine.render_frame(times[i], fbo.target());
      frames.push_back(fbo.read_pixels());
    }
    return frames;
  };

  const std::vector<core::FrameTime> invalid{
      {-5.0, -1.0, 1}, {kNaN, kNaN, 2}, {-kInf, kInf, 3}, {kInf, 0.0, 4}, {-0.5, -1e-9, 5}};
  const std::vector<core::FrameTime> zero(invalid.size(), core::FrameTime{0.0, 0.0, 0});
  const std::vector<ImageBuffer> first = run(invalid);
  const std::vector<ImageBuffer> second = run(invalid);
  const std::vector<ImageBuffer> reference = run(zero);
  for (std::size_t i = 0; i < first.size(); ++i) {
    INFO("frame " << i);
    CHECK(first[i].rgba == second[i].rgba);
    CHECK(first[i].rgba == reference[i].rgba);
  }
}

// Frame times are clamped to [1 ms, 1 s] instead of overflowing the FPS or bringing it to 0.
// The fixture's border color follows the preset's `fps` variable.
TEST_CASE("ProjectMEngine clamps delta_seconds", "[projectm]") {
  require_gl(); // A skip inside the CHECKs below would count as a failure.
  const core::WavData clicks = core::generate_click_track({kRate, 2, 1.0}, 120.0);
  auto run = [&](double delta) {
    require_gl();
    OffscreenFramebuffer fbo(kWidth, kHeight);
    ProjectMEngine engine;
    REQUIRE(engine.load_preset(preset(kFpsBorder), {}));
    for (std::size_t i = 0; i < 10; ++i) {
      engine.submit_audio(
          {std::span(clicks.samples).subspan(i * kSamplesPerFrame, kSamplesPerFrame), kRate, 2});
      engine.render_frame({static_cast<double>(i) / 60.0, delta, i}, fbo.target());
    }
    return fbo.read_pixels();
  };
  CHECK(run(1e-12).rgba == run(1e-3).rgba);
  CHECK(run(1e6).rgba == run(1.0).rgba);
  // The two clamp ends render differently, so the checks above are not vacuous.
  CHECK(run(1e-3).rgba != run(1.0).rgba);
}

// The fixture's border color is a quarter of bass (red), bass_att (green), and mid (blue).
TEST_CASE("ProjectMEngine scales bass and bass_att around 1", "[projectm]") {
  struct Levels {
    double bass, bass_att, mid;
  };
  const auto levels = [](const ImageBuffer& image) {
    const auto level = [&](std::size_t channel) { return image.rgba.at(channel) * 4.0 / 255.0; };
    return Levels{level(0), level(1), level(2)};
  };
  // Loud, then quiet, so the levels pass 1 in both directions. Two octaves apart, one in each band.
  core::WavData tone = core::generate_sine({kRate, 2, 1.0}, 1000.0);
  const core::WavData mid_tone = core::generate_sine({kRate, 2, 1.0}, 6000.0);
  for (std::size_t i = 0; i < tone.samples.size(); ++i) {
    const bool loud = i / (kSamplesPerFrame * 10) % 2 == 0;
    tone.samples[i] = (loud ? 0.4F : 0.1F) * (tone.samples[i] + mid_tone.samples[i]);
  }
  const Run plain = render_run(tone, kBassBorder);
  const Run none = render_run(tone, kBassBorder, {}, 0);
  const Run twice = render_run(tone, kBassBorder, {}, 200);
  const Run beyond = render_run(tone, kBassBorder, {}, 1000);

  constexpr double kTolerance = 0.05; // Three steps of an 8-bit color.
  double lowest = 1.0;
  double highest = 1.0;
  for (std::size_t i = 0; i < kFrames; ++i) {
    INFO("frame " << i);
    const Levels at_100 = levels(plain.frames[i]);
    const Levels at_0 = levels(none.frames[i]);
    const Levels at_200 = levels(twice.frames[i]);
    lowest = std::min(lowest, at_100.bass);
    highest = std::max(highest, at_100.bass);
    const auto doubled = [](double level) { return std::clamp(2.0 * level - 1.0, 0.0, 4.0); };
    CHECK(std::abs(at_0.bass - 1.0) < kTolerance);
    CHECK(std::abs(at_0.bass_att - 1.0) < kTolerance);
    CHECK(std::abs(at_200.bass - doubled(at_100.bass)) < kTolerance);
    CHECK(std::abs(at_200.bass_att - doubled(at_100.bass_att)) < kTolerance);
    CHECK(at_0.mid == at_100.mid);
    CHECK(at_200.mid == at_100.mid);
    CHECK(beyond.frames[i].rgba == twice.frames[i].rgba);
  }
  // Below 0.5 the doubled level is negative before the clamp.
  CHECK(lowest < 0.5);
  CHECK(highest > 1.3);
}

TEST_CASE("ProjectMEngine changes the bass reaction while a preset plays", "[projectm]") {
  require_gl();
  OffscreenFramebuffer fbo(kWidth, kHeight);
  const core::WavData clicks = core::generate_click_track({kRate, 2, 1.0}, 120.0);
  // `percent` applies to the first half only; the second half is back at 100%.
  const auto run = [&](std::optional<int> percent) {
    ProjectMEngine engine;
    REQUIRE(engine.load_preset(preset(kBassBorder), {}));
    core::FixedStepClock clock;
    std::vector<ImageBuffer> frames;
    for (std::size_t i = 0; i < kFrames; ++i) {
      if (percent && (i == 0 || i == kFrames / 2)) {
        engine.set_bass_reaction_percent(i == 0 ? *percent : 100);
      }
      engine.submit_audio(
          {std::span(clicks.samples).subspan(i * kSamplesPerFrame, kSamplesPerFrame), kRate, 2});
      engine.render_frame(clock.advance(), fbo.target());
      frames.push_back(fbo.read_pixels());
    }
    return frames;
  };
  const std::vector<ImageBuffer> untouched = run(std::nullopt);
  const std::vector<ImageBuffer> explicit_100 = run(100);
  const std::vector<ImageBuffer> flat_first = run(0);
  bool first_half_differs = false;
  for (std::size_t i = 0; i < kFrames; ++i) {
    INFO("frame " << i);
    CHECK(explicit_100[i].rgba == untouched[i].rgba); // 100% is the default, to the bit.
    if (i < kFrames / 2) {
      first_half_differs = first_half_differs || flat_first[i].rgba != untouched[i].rgba;
    } else { // Nothing of the old setting lingers in the averages.
      CHECK(flat_first[i].rgba == untouched[i].rgba);
    }
  }
  CHECK(first_half_differs);
}

// Renders `seconds` at `fps` and returns every frame.
std::vector<ImageBuffer> render_at(int fps, double seconds, const std::string& preset_path,
                                   const core::WavData& wav, bool catch_up = true) {
  require_gl();
  OffscreenFramebuffer fbo(kWidth, kHeight);
  ProjectMEngine engine;
  engine.set_catch_up(catch_up);
  REQUIRE(engine.load_preset(preset(preset_path), {}));
  core::FixedStepClock clock(1.0 / fps);
  const std::size_t block = kRate / static_cast<std::size_t>(fps) * 2;
  std::vector<ImageBuffer> frames;
  for (std::size_t i = 0; i < static_cast<std::size_t>(seconds * fps); ++i) {
    engine.submit_audio({std::span(wav.samples).subspan(i * block, block), kRate, 2});
    engine.render_frame(clock.advance(), fbo.target());
    frames.push_back(fbo.read_pixels());
  }
  return frames;
}

double mean_level(const ImageBuffer& image) {
  double sum = 0.0;
  for (std::size_t i = 0; i < image.rgba.size(); ++i) {
    sum += i % 4 == 3 ? 0.0 : image.rgba[i];
  }
  return sum / (255.0 * 3.0 * kWidth * kHeight);
}

// #201: MilkDrop's trails and motion are defined per step, so with one step per displayed frame
// they ran at half speed at 30 fps, twice at 120, and three times at 180.
TEST_CASE("ProjectMEngine moves and fades presets alike at any frame rate", "[projectm]") {
  constexpr double kSeconds = 3.0;
  constexpr int kPictures = 30; // Per second; every rate has a frame at each of these moments.
  // Silence, because a step hears only the newest 576 samples: at another moment it hears another
  // part of the music, between two runs at 60 fps as well.
  const core::WavData silence = core::generate_silence({kRate, 2, kSeconds});
  struct Look {
    double level = 0.0;
    double motion = 0.0;      // Over 1/30 s.
    double long_motion = 0.0; // Over 1/3 s, which long trails bring down less.
  };
  const auto look = [&](int fps) {
    const std::vector<ImageBuffer> frames = render_at(fps, kSeconds, kTrail, silence);
    const std::size_t every = static_cast<std::size_t>(fps / kPictures);
    std::vector<const ImageBuffer*> pictures;
    for (std::size_t i = every - 1; i < frames.size(); i += every) {
      pictures.push_back(&frames[i]);
    }
    Look result;
    for (std::size_t i = kPictures; i + 10 < pictures.size(); ++i) {
      result.level += mean_level(*pictures[i]);
      result.motion += mean_abs_diff(*pictures[i], *pictures[i + 1]);
      result.long_motion += mean_abs_diff(*pictures[i], *pictures[i + 10]);
    }
    return result;
  };
  const Look at_60 = look(60);
  REQUIRE(at_60.level > 0.0);
  REQUIRE(at_60.motion > 0.0);
  for (const int fps : {30, 120, 180}) {
    const Look other = look(fps);
    INFO(fps << " fps: level " << other.level / at_60.level << ", motion "
             << other.motion / at_60.motion << ", over 1/3 s "
             << other.long_motion / at_60.long_motion);
    CHECK(std::abs(other.level / at_60.level - 1.0) < 0.03);
    CHECK(std::abs(other.motion / at_60.motion - 1.0) < 0.05);
    CHECK(std::abs(other.long_motion / at_60.long_motion - 1.0) < 0.05);
  }
}

TEST_CASE("ProjectMEngine shows every other 60 fps picture at 30 fps", "[projectm]") {
  const core::WavData clicks = core::generate_click_track({kRate, 2, 1.0}, 120.0);
  for (const std::string& path : {kBassPulse, kShaderGlow, kTrail}) {
    INFO("preset: " << path);
    const std::vector<ImageBuffer> at_60 = render_at(60, 1.0, path, clicks);
    const std::vector<ImageBuffer> at_30 = render_at(30, 1.0, path, clicks);
    const std::vector<ImageBuffer> one_step = render_at(30, 1.0, path, clicks, false);
    REQUIRE(at_60.size() == 2 * at_30.size());
    for (std::size_t i = 0; i < at_30.size(); ++i) {
      INFO("frame " << i);
      REQUIRE(at_30[i].rgba == at_60[2 * i + 1].rgba);
    }
    // Without catching up it runs half of the steps.
    CHECK(one_step.back().rgba != at_30.back().rgba);
  }
}

TEST_CASE("ProjectMEngine draws distinct pictures between two steps", "[projectm]") {
  const core::WavData clicks = core::generate_click_track({kRate, 2, 1.0}, 120.0);
  for (const int fps : {120, 180}) {
    INFO(fps << " fps");
    const std::vector<ImageBuffer> frames = render_at(fps, 1.0, kBassPulse, clicks);
    const std::size_t parts = static_cast<std::size_t>(fps / 60);
    // Frame 0 is a step, and so is every parts-th one after it.
    for (std::size_t step = parts * 10; step + parts < frames.size(); step += parts) {
      INFO("frame " << step);
      const double whole = mean_abs_diff(frames[step], frames[step + parts]);
      REQUIRE(whole > 0.0);
      for (std::size_t i = 0; i < parts; ++i) {
        // Each part of the way is as long as the others, give or take the rounding to 8 bits.
        const double part = mean_abs_diff(frames[step + i], frames[step + i + 1]);
        CHECK(std::abs(part - whole / static_cast<double>(parts)) < 1.0 / 255.0);
        CHECK(part > 0.0);
      }
    }
  }
}

TEST_CASE("ProjectMEngine follows target resizes between two steps", "[projectm]") {
  require_gl();
  OffscreenFramebuffer fbo(kWidth, kHeight);
  ProjectMEngine engine;
  REQUIRE(engine.load_preset(preset(kBassPulse), {}));
  const core::WavData tone = core::generate_sine({kRate, 2, 0.5}, 110.0);
  const std::size_t block = kRate / 180 * 2;
  core::FixedStepClock clock(1.0 / 180.0);
  for (std::size_t i = 0; i < 20; ++i) {
    if (i == 11) {
      fbo.resize(64, 64);
    }
    engine.submit_audio({std::span(tone.samples).subspan(i * block, block), kRate, 2});
    engine.render_frame(clock.advance(), fbo.target());
    INFO("frame " << i);
    CHECK_FALSE(fbo.read_pixels().is_all_black());
  }
}

TEST_CASE("ProjectMEngine treats non-finite PCM as silence", "[projectm]") {
  const Run silent = render_run(core::generate_silence({kRate, 2, 1.0}));

  std::vector<float> bad(kSamplesPerFrame * kFrames, std::numeric_limits<float>::quiet_NaN());
  bad[1] = std::numeric_limits<float>::infinity();
  core::WavData poisoned;
  poisoned.samples = std::move(bad);
  const Run run = render_run(poisoned);
  CHECK(run.frames.back().rgba == silent.frames.back().rgba);
}

TEST_CASE("ProjectMEngine reports preset load failures via on_preset_error", "[projectm]") {
  require_gl();
  std::string reported_preset;
  std::string reported_reason;
  ProjectMConfig config;
  config.on_preset_error = [&](std::string_view p, std::string_view r) {
    reported_preset = std::string(p);
    reported_reason = std::string(r);
  };
  ProjectMEngine engine(config);
  CHECK_FALSE(engine.load_preset({"missing", "/nonexistent/spectrae_missing.milk"}, {}));
  CHECK(reported_preset == "/nonexistent/spectrae_missing.milk");
  CHECK_FALSE(reported_reason.empty());
}

} // namespace
} // namespace spectrae
