#include "adapters/engine_native/native_shader_engine.hpp"
#include "adapters/render_gl/headless_egl.hpp"
#include "adapters/render_gl/image_buffer.hpp"
#include "adapters/render_gl/offscreen_framebuffer.hpp"
#include "core/clock.hpp"
#include "core/wav.hpp"
#include "hosts/desktop/gl_compositor.hpp"
#include "hosts/desktop/host_support.hpp"
#include "spectrae_gl/gl.hpp"
#include "tools/triage/flash.hpp"
#include "tools/triage/thumbnail.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <vector>

namespace spectrae {
namespace {

using adapters::engine_native::NativeShaderEngine;
using adapters::render_gl::HeadlessEglContext;
using adapters::render_gl::ImageBuffer;
using adapters::render_gl::OffscreenFramebuffer;

constexpr std::uint32_t kWidth = 160;
constexpr std::uint32_t kHeight = 90;
constexpr std::uint32_t kRate = 48000;
constexpr std::size_t kSamplesPerFrame = kRate / 60 * 2; // One 60 FPS frame of stereo PCM.
constexpr std::size_t kFrames = 60;

// One context for the whole test binary: EGL displays are process-wide anyway.
HeadlessEglContext& context() {
  static HeadlessEglContext ctx;
  return ctx;
}

// Desktop OpenGL 3.3 Core, what the Windows host runs.
HeadlessEglContext& core_context() {
  static HeadlessEglContext ctx(adapters::render_gl::HeadlessGlApi::GlCore33);
  return ctx;
}

ports::PresetRef preset(std::string_view id) {
  return {std::string(id), ""};
}

struct Run {
  std::vector<ImageBuffer> frames;

  // Mean frame-to-frame change over the run.
  [[nodiscard]] double motion() const {
    double sum = 0.0;
    for (std::size_t i = 1; i < frames.size(); ++i) {
      sum += mean_abs_diff(frames[i - 1], frames[i]);
    }
    return sum / static_cast<double>(frames.size() - 1);
  }

  [[nodiscard]] double luminance() const {
    double sum = 0.0;
    for (const ImageBuffer& frame : frames) {
      sum += frame.mean_luminance();
    }
    return sum / static_cast<double>(frames.size());
  }
};

// Feeds `wav` one video frame at a time into a fresh engine and reads back every frame.
Run render_run(const core::WavData& wav,
               std::string_view preset_id = NativeShaderEngine::kSpectrumBars) {
  context().make_current();
  OffscreenFramebuffer fbo(kWidth, kHeight);
  NativeShaderEngine engine;
  REQUIRE(engine.load_preset(preset(preset_id), {}));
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

TEST_CASE("HeadlessEglContext runs OpenGL ES 3.0 on Mesa llvmpipe without a display",
          "[render][egl]") {
  // CTest sets LIBGL_ALWAYS_SOFTWARE=1 so every machine renders with the same rasterizer.
  const std::string renderer = context().renderer();
  INFO("GL_RENDERER: " << renderer);
  CHECK(renderer.find("llvmpipe") != std::string::npos);
}

TEST_CASE("OffscreenFramebuffer reads back top row first", "[render][egl]") {
  context().make_current();
  OffscreenFramebuffer fbo(4, 2);
  const ports::RenderTarget target = fbo.target();
  REQUIRE(target.framebuffer != 0);
  CHECK(target.width == 4);
  CHECK(target.height == 2);

  // GL row 0 is the bottom: paint it red and the top row blue.
  glBindFramebuffer(GL_FRAMEBUFFER, target.framebuffer);
  glEnable(GL_SCISSOR_TEST);
  glScissor(0, 0, 4, 1);
  glClearColor(1.0F, 0.0F, 0.0F, 1.0F);
  glClear(GL_COLOR_BUFFER_BIT);
  glScissor(0, 1, 4, 1);
  glClearColor(0.0F, 0.0F, 1.0F, 1.0F);
  glClear(GL_COLOR_BUFFER_BIT);
  glDisable(GL_SCISSOR_TEST);

  const ImageBuffer image = fbo.read_pixels();
  REQUIRE(image.width == 4);
  REQUIRE(image.height == 2);
  REQUIRE(image.rgba.size() == 4 * 2 * 4);
  const std::vector<std::uint8_t> blue{0, 0, 255, 255};
  const std::vector<std::uint8_t> red{255, 0, 0, 255};
  CHECK(std::vector<std::uint8_t>(image.rgba.begin(), image.rgba.begin() + 4) == blue);
  CHECK(std::vector<std::uint8_t>(image.rgba.end() - 4, image.rgba.end()) == red);

  fbo.resize(8, 6);
  CHECK(fbo.target().width == 8);
  CHECK(fbo.target().height == 6);
  CHECK(fbo.read_pixels().rgba.size() == 8 * 6 * 4);
}

TEST_CASE("OffscreenFramebuffer preserves state on resize error, drains GL errors, and ignores "
          "scissor on clear",
          "[render][egl]") {
  context().make_current();
  while (glGetError() != GL_NO_ERROR) {
  }

  // Scissor must not block the initial clear, and its enabled state must be preserved.
  glEnable(GL_SCISSOR_TEST);
  glScissor(0, 0, 1, 1);
  OffscreenFramebuffer fbo(8, 6);
  CHECK(glIsEnabled(GL_SCISSOR_TEST) == GL_TRUE);
  glDisable(GL_SCISSOR_TEST);

  const ImageBuffer cleared = fbo.read_pixels();
  REQUIRE(cleared.rgba.size() == 8 * 6 * 4);
  for (std::size_t i = 0; i < cleared.rgba.size(); i += 4) {
    REQUIRE(cleared.rgba[i + 0] == 0);
    REQUIRE(cleared.rgba[i + 1] == 0);
    REQUIRE(cleared.rgba[i + 2] == 0);
    REQUIRE(cleared.rgba[i + 3] == 255);
  }

  // Failed resize preserves old dimensions/attachments and drains all queued GL errors.
  GLint max_tex = 0;
  glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_tex);
  const auto oversized = static_cast<std::uint32_t>(max_tex) + 1U;
  CHECK_THROWS(fbo.resize(oversized, oversized));
  CHECK(glGetError() == GL_NO_ERROR);
  CHECK(fbo.target().width == 8);
  CHECK(fbo.target().height == 6);
  CHECK(fbo.read_pixels().rgba.size() == 8 * 6 * 4);

  CHECK_THROWS(fbo.resize(0, 6));
  CHECK(fbo.target().width == 8);
  CHECK(fbo.target().height == 6);
}

TEST_CASE("NativeShaderEngine reports its capabilities", "[render][engine]") {
  NativeShaderEngine engine;
  const ports::EngineCapabilities caps = engine.capabilities();
  CHECK(caps.name == "native");
  CHECK_FALSE(caps.supports_milkdrop_presets);
  CHECK_FALSE(caps.supports_mesh_size);
}

TEST_CASE("NativeShaderEngine renders a tone as a non-black, non-flat frame", "[render][engine]") {
  for (const std::string_view id :
       {NativeShaderEngine::kSpectrumBars, NativeShaderEngine::kRadialWave}) {
    INFO("preset: " << id);
    const Run run = render_run(core::generate_sine({kRate, 2, 1.0}, 440.0), id);
    const ImageBuffer& last = run.frames.back();
    CHECK_FALSE(last.is_all_black());
    CHECK(last.has_nonzero_variance());
  }
}

TEST_CASE("NativeShaderEngine output is bit-exact for identical input", "[render][engine]") {
  const core::WavData clicks = core::generate_click_track({kRate, 2, 1.0}, 120.0);
  const Run first = render_run(clicks);
  const Run second = render_run(clicks);
  REQUIRE(first.frames.size() == second.frames.size());
  for (std::size_t i = 0; i < first.frames.size(); ++i) {
    INFO("frame " << i);
    REQUIRE(first.frames[i].rgba == second.frames[i].rgba);
  }

  // Rendering the same FrameTime again does not advance anything.
  context().make_current();
  OffscreenFramebuffer fbo(kWidth, kHeight);
  NativeShaderEngine engine;
  engine.submit_audio({std::span(clicks.samples).first(kSamplesPerFrame), kRate, 2});
  const core::FrameTime time{0.5, 1.0 / 60.0, 30};
  engine.render_frame(time, fbo.target());
  const ImageBuffer once = fbo.read_pixels();
  engine.render_frame(time, fbo.target());
  CHECK(fbo.read_pixels().rgba == once.rgba);
}

TEST_CASE("NativeShaderEngine switches presets and rejects unknown ids", "[render][engine]") {
  context().make_current();
  OffscreenFramebuffer fbo(kWidth, kHeight);
  NativeShaderEngine engine;
  const core::WavData tone = core::generate_sine({kRate, 2, 0.1}, 440.0);
  engine.submit_audio({std::span(tone.samples).first(kSamplesPerFrame), kRate, 2});
  const core::FrameTime time{1.0, 1.0 / 60.0, 60};

  engine.render_frame(time, fbo.target()); // Default preset: spectrum bars.
  const ImageBuffer bars = fbo.read_pixels();

  CHECK_FALSE(engine.load_preset(preset("milk:unknown"), {}));
  engine.render_frame(time, fbo.target());
  CHECK(fbo.read_pixels().rgba == bars.rgba);

  REQUIRE(engine.load_preset(preset(NativeShaderEngine::kRadialWave), {1.0}));
  engine.render_frame(time, fbo.target());
  const ImageBuffer radial = fbo.read_pixels();
  CHECK(mean_abs_diff(bars, radial) > 0.01);

  REQUIRE(engine.load_preset(preset(NativeShaderEngine::kSpectrumBars), {}));
  engine.render_frame(time, fbo.target());
  CHECK(fbo.read_pixels().rgba == bars.rgba);
}

TEST_CASE("NativeShaderEngine reacts to audio far more than to silence",
          "[render][engine][react]") {
  const Run silence = render_run(core::generate_silence({kRate, 2, 1.0}));
  const Run clicks = render_run(core::generate_click_track({kRate, 2, 1.0}, 120.0));
  const Run tone = render_run(core::generate_sine({kRate, 2, 1.0}, 440.0));

  INFO("motion silence=" << silence.motion() << " clicks=" << clicks.motion());
  INFO("luminance silence=" << silence.luminance() << " tone=" << tone.luminance());
  CHECK_FALSE(silence.frames.back().is_all_black());
  CHECK(clicks.motion() > 10.0 * silence.motion());
  CHECK(tone.luminance() > 1.5 * silence.luminance());
}

TEST_CASE("NativeShaderEngine treats non-finite PCM as silence", "[render][engine]") {
  context().make_current();
  OffscreenFramebuffer fbo(kWidth, kHeight);
  const core::FrameTime time{0.25, 1.0 / 60.0, 15};

  NativeShaderEngine silent;
  const std::vector<float> zeros(kSamplesPerFrame, 0.0F);
  silent.submit_audio({zeros, kRate, 2});
  silent.render_frame(time, fbo.target());
  const ImageBuffer expected = fbo.read_pixels();

  NativeShaderEngine poisoned;
  std::vector<float> bad(kSamplesPerFrame, std::numeric_limits<float>::quiet_NaN());
  bad[1] = std::numeric_limits<float>::infinity();
  poisoned.submit_audio({bad, kRate, 2});
  poisoned.render_frame(time, fbo.target());
  CHECK(fbo.read_pixels().rgba == expected.rgba);
}

TEST_CASE("GpuFrameTimer reports frame GPU time without blocking, or stays off cleanly",
          "[render][egl]") {
  const bool core33 = GENERATE(false, true);
  INFO("OpenGL 3.3 Core: " << core33);
  (core33 ? core_context() : context()).make_current();
  OffscreenFramebuffer fbo(64, 64);
  hosts::desktop::GpuFrameTimer timer;
  REQUIRE(glGetError() == GL_NO_ERROR);
  std::optional<double> result;
  for (int frame = 0; frame < 500 && !result; ++frame) {
    timer.begin();
    glBindFramebuffer(GL_FRAMEBUFFER, fbo.target().framebuffer);
    glClearColor(0.2F, 0.4F, 0.6F, 1.0F);
    glClear(GL_COLOR_BUFFER_BIT);
    timer.end();
    glFlush();
    result = timer.poll();
    if (!result) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }
  CHECK(glGetError() == GL_NO_ERROR);
  if (timer.supported()) {
    REQUIRE(result.has_value());
    CHECK(*result >= 0.0);
    CHECK(std::isfinite(*result));
  } else {
    CHECK_FALSE(result.has_value());
  }

  // A discarded frame is drained once its result is ready but never reported; the next one is.
  const auto measured_frame = [&] {
    timer.begin();
    glClear(GL_COLOR_BUFFER_BIT);
    timer.end();
  };
  measured_frame();
  timer.discard_in_flight();
  glFinish();
  CHECK_FALSE(timer.poll().has_value());
  measured_frame();
  glFinish();
  CHECK(timer.poll().has_value() == timer.supported());
  CHECK(glGetError() == GL_NO_ERROR);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

TEST_CASE("OpenGL 3.3 Core renders the native engine exactly like GLES 3.0", "[render][engine]") {
  const core::WavData tone = core::generate_sine({kRate, 2, 0.1}, 440.0);
  const auto render = [&](HeadlessEglContext& ctx, std::string_view id) {
    ctx.make_current();
    OffscreenFramebuffer fbo(kWidth, kHeight);
    NativeShaderEngine engine;
    REQUIRE(engine.load_preset(preset(id), {}));
    engine.submit_audio({std::span(tone.samples).first(kSamplesPerFrame), kRate, 2});
    engine.render_frame({1.0, 1.0 / 60.0, 60}, fbo.target());
    return fbo.read_pixels();
  };
  core_context().make_current();
  REQUIRE_FALSE(gl::is_gles_version(gl::current_version()));
  for (const std::string_view id :
       {NativeShaderEngine::kSpectrumBars, NativeShaderEngine::kRadialWave}) {
    INFO("preset: " << id);
    const ImageBuffer core33 = render(core_context(), id);
    CHECK_FALSE(core33.is_all_black());
    CHECK(core33.rgba == render(context(), id).rgba);
  }
}

// It draws every frame from the time and the sound alone, so unlike MilkDrop it has no steps.
TEST_CASE("NativeShaderEngine presets look alike at any frame rate", "[render][native]") {
  constexpr std::size_t kSeconds = 4;
  constexpr std::size_t kPictures = 30; // Per second; every rate has a frame at each of these.
  const core::WavData music =
      tools::triage::generate_thumbnail_music({kRate, 2, static_cast<double>(kSeconds)});
  const std::span<const float> pcm(music.samples);
  for (const core::PresetMetadata& builtin : hosts::desktop::native_builtin_presets()) {
    const auto run_at = [&](std::size_t fps) {
      context().make_current();
      OffscreenFramebuffer fbo(kWidth, kHeight);
      NativeShaderEngine engine;
      REQUIRE(engine.load_preset(preset(builtin.id), {}));
      core::FixedStepClock clock(1.0 / static_cast<double>(fps));
      Run run;
      for (std::size_t i = 0; i < kSeconds * fps; ++i) {
        const std::size_t begin = i * kRate / fps * 2;
        engine.submit_audio({pcm.subspan(begin, (i + 1) * kRate / fps * 2 - begin), kRate, 2});
        engine.render_frame(clock.advance(), fbo.target());
        if ((i + 1) % (fps / kPictures) == 0) {
          run.frames.push_back(fbo.read_pixels());
        }
      }
      return run;
    };
    const Run at_60 = run_at(60);
    for (const std::size_t fps : {30U, 120U, 180U}) {
      const Run other = run_at(fps);
      INFO(builtin.id << " at " << fps << " fps");
      // Shorter blocks look for the peaks of the sound more often, which holds the bars a bit
      // higher.
      CHECK(other.luminance() == Catch::Approx(at_60.luminance()).epsilon(0.10));
      CHECK(other.motion() == Catch::Approx(at_60.motion()).epsilon(0.15));
    }
  }
}

// native_builtin_presets() holds the numbers of the next two tests, measured the way triage does.
TEST_CASE("NativeShaderEngine presets move as much as their mood says",
          "[render][native][motion]") {
  constexpr std::size_t kTriageFrames = 30;
  const core::WavData clicks = core::generate_click_track({kRate, 2, 1.0}, 120.0);
  const std::span<const float> pcm(clicks.samples);
  for (const core::PresetMetadata& builtin : hosts::desktop::native_builtin_presets()) {
    INFO("preset: " << builtin.id);
    context().make_current();
    OffscreenFramebuffer fbo(kWidth, kHeight);
    NativeShaderEngine engine;
    REQUIRE(engine.load_preset(preset(builtin.id), {}));
    core::FixedStepClock clock;
    Run run;
    for (std::size_t i = 0; i < kTriageFrames; ++i) {
      engine.submit_audio({pcm.subspan(i * kSamplesPerFrame, kSamplesPerFrame), kRate, 2});
      engine.render_frame(clock.advance(), fbo.target());
      run.frames.push_back(fbo.read_pixels());
    }
    REQUIRE(builtin.avg_motion.has_value());
    CHECK(*builtin.avg_motion == Catch::Approx(run.motion()).margin(0.0005));
  }
}

// Spectrum bars also plays when every other visual is skipped for flashing.
TEST_CASE("NativeShaderEngine presets stay within the flash limit", "[render][native][flashing]") {
  const core::WavData music = tools::triage::generate_thumbnail_music({kRate, 2, 12.0});
  for (const core::PresetMetadata& builtin : hosts::desktop::native_builtin_presets()) {
    INFO("preset: " << builtin.id);
    context().make_current();
    OffscreenFramebuffer fbo(kWidth, kHeight);
    NativeShaderEngine engine;
    REQUIRE(engine.load_preset(preset(builtin.id), {}));
    core::FixedStepClock clock;
    tools::triage::FlashMeter meter(kWidth, kHeight);
    const std::span<const float> pcm(music.samples);
    for (std::size_t at = 0; at + kSamplesPerFrame <= pcm.size(); at += kSamplesPerFrame) {
      engine.submit_audio({pcm.subspan(at, kSamplesPerFrame), kRate, 2});
      engine.render_frame(clock.advance(), fbo.target());
      meter.add_frame(fbo.read_pixels().rgba);
    }
    CHECK(static_cast<float>(meter.flashes_per_second()) == builtin.flashes_per_second);
    CHECK_FALSE(core::is_flashing(builtin));
  }
}

} // namespace
} // namespace spectrae
