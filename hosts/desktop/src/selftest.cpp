#include "modes.hpp"
#include "runtime.hpp"
#include "shell/build_version.hpp"
#include "shell/controller.hpp"
#include "shell/host_support.hpp"
#include "shell/transfer_message.hpp"

#include "adapters/preset_manifest/preset_import_export.hpp"
#include "adapters/render_gl/image_buffer.hpp"
#include "ports/i_clock.hpp"
#include "ui/software_raster.hpp"

#if SPECTRAE_DESKTOP_HAS_GL
#include "adapters/render_gl/offscreen_framebuffer.hpp"
#include "gl_window.hpp"
#include "shell/gl_compositor.hpp"
#include "shell/gl_overlay_renderer.hpp"
#if defined(_WIN32)
#include "sdl_session.hpp"
#else
#include "adapters/render_gl/headless_egl.hpp"
#endif
#endif

#include <chrono>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace spectrae::hosts::desktop {
namespace {

constexpr double kFrameSeconds = 1.0 / 60.0;
constexpr std::uint64_t kSelftestSeed = 20;

using Ms = std::chrono::duration<double, std::milli>;

// Drives scripted input over the run and records what the overlay did on each frame.
class Script {
public:
  Script(shell::Controller& controller, shell::SelftestReport& report, bool expect_fullscreen)
      : controller_(controller), report_(report) {
    const ui::UiState& initial = controller.state();
    report.starts_pure_fullscreen =
        initial.fullscreen == expect_fullscreen && !initial.has_content();
  }

  // Applies the input for frame `index` and advances the controller one frame.
  void before_frame(std::uint32_t index) {
    const std::uint32_t n = report_.frames_requested;
    const auto at = [&](std::uint32_t num, std::uint32_t den) { return index == n * num / den; };
    if (at(1, 3)) {
      controller_.handle_key(shell::Key::H);
      controller_.handle_key(shell::Key::Right);
    }
    if (at(1, 2)) {
      controller_.handle_key(shell::Key::D);
      controller_.handle_key(shell::Key::V);
    }
    if (at(2, 3)) {
      controller_.handle_key(shell::Key::Escape); // Closes the library.
      controller_.handle_key(shell::Key::Escape); // Hides the controls.
      controller_.handle_key(shell::Key::L);
    }
    if (at(5, 6)) {
      // Like a pick in the library, then hides the controls that shows.
      controller_.dispatch(ui::UiAction::SelectPreset,
                           {.visual_id = std::string(shell::kSpectrumBarsId)});
      controller_.handle_key(shell::Key::Escape);
    }
    controller_.tick(kFrameSeconds);
  }

  void after_frame(bool overlay_drawn, bool non_black, double ms) {
    ++report_.frames_rendered;
    if (controller_.state().has_content()) { // A message outlives the controls.
      ++report_.overlay_visible_frames;
    } else {
      ++report_.overlay_hidden_frames;
    }
    report_.overlay_drawn_frames += overlay_drawn ? 1U : 0U;
    report_.non_black_frames += non_black ? 1U : 0U;
    frame_ms_.push_back(ms);
  }

  void finish(const Pipeline& pipeline) {
    report_.timing = shell::frame_percentiles(frame_ms_);
    report_.final_scale = pipeline.session->director().latest_resolution().scale;
    report_.presets_loaded = pipeline.session->stats().presets_loaded;
    report_.engine_switches = static_cast<std::uint32_t>(pipeline.engine_switches());
    report_.escape_quits_when_hidden =
        !controller_.state().overlay_visible() &&
        controller_.handle_key(shell::Key::Escape) == shell::HostRequest::Quit;
  }

private:
  shell::Controller& controller_;
  shell::SelftestReport& report_;
  std::vector<double> frame_ms_;
};

bool is_screenshot_frame(const DesktopCliOptions& options, std::uint32_t index) {
  // The library opens halfway through and closes at 2/3: by then it is in place.
  return options.screenshot && index == options.frames * 5U / 8U;
}

void save_screenshot(const std::filesystem::path& path, adapters::render_gl::ImageBuffer image) {
  std::error_code ec;
  if (path.has_parent_path()) {
    std::filesystem::create_directories(path.parent_path(), ec);
  }
  if (!adapters::render_gl::write_png_file(path, image)) {
    throw std::runtime_error("cannot write screenshot " + path.string());
  }
}

ui::Viewport selftest_viewport(const DesktopCliOptions& options) {
  return ui::Viewport{"desktop", options.width, options.height, 1.0F, false};
}

// No GL engine (--engine none, or Windows without a GPU driver): Session and the overlay over a
// test pattern.
void run_software(const DesktopCliOptions& options, AudioSetup& audio,
                  shell::SelftestReport& report) {
  ports::FixedClock clock(kFrameSeconds);
  std::unique_ptr<Pipeline> pipeline =
      make_pipeline(EngineKind::None, options, {}, clock, audio.source.get(), kSelftestSeed);
  shell::Controller controller(options.fullscreen);
  controller.set_viewport(selftest_viewport(options));
  controller.set_audio_label(audio.label);
  controller.set_audio_banner(audio.banner);
  controller.bind_director(&pipeline->session->director());
  report.renderer = "software";
  Script script(controller, report, options.fullscreen);

  const ui::RgbaImage base = ui::make_test_pattern(options.width, options.height);
  ui::RgbaImage frame = base;
  std::optional<std::pair<std::uint64_t, ui::Reveals>> composed;
  bool composed_has_overlay = false;
  for (std::uint32_t i = 0; i < options.frames; ++i) {
    script.before_frame(i);
    const auto start = std::chrono::steady_clock::now();
    if (controller.visual_covered()) {
      pipeline->session->tick_covered();
    } else {
      pipeline->session->tick({0, options.width, options.height});
    }
    const ui::UiState& state = controller.state();
    const std::pair look{controller.revision(), state.reveals};
    if (composed != look) {
      frame = base;
      if (state.has_content()) {
        ui::SoftwareOverlayRenderer renderer(frame);
        renderer.render_overlay(state, controller.viewport(), ui::InputMode::Pointer);
      }
      composed_has_overlay = state.has_content() && frame.rgba != base.rgba;
      composed = look;
    }
    const double ms = Ms(std::chrono::steady_clock::now() - start).count();
    bool non_black = false;
    for (std::size_t p = 0; p + 2 < frame.rgba.size() && !non_black; p += 4) {
      non_black = frame.rgba[p] != 0U || frame.rgba[p + 1] != 0U || frame.rgba[p + 2] != 0U;
    }
    if (is_screenshot_frame(options, i)) {
      save_screenshot(*options.screenshot, {frame.width, frame.height, frame.rgba});
    }
    script.after_frame(composed_has_overlay, non_black, ms);
  }
  script.finish(*pipeline);
}

#if SPECTRAE_DESKTOP_HAS_GL
#if defined(_WIN32)
// WGL only creates a context for a window, so a hidden one stands in for headless EGL.
class SelftestGlContext {
public:
  [[nodiscard]] std::string renderer() const {
    return window_.renderer();
  }

private:
  SdlSession sdl_;
  GlWindow window_{64, 64, SDL_WINDOW_HIDDEN};
};
#else
using SelftestGlContext = adapters::render_gl::HeadlessEglContext;
#endif

// Throws GlUnavailable before touching `report` when the machine has no usable GL context.
void run_gl(const DesktopCliOptions& options, const UserDataPaths& data, EngineKind kind,
            AudioSetup& audio, shell::SelftestReport& report) {
  using adapters::render_gl::OffscreenFramebuffer;

  const SelftestGlContext context;
  report.renderer = context.renderer();
  report.gl = true;
  ports::FixedClock clock(kFrameSeconds);
  const std::uint32_t w = options.width;
  const std::uint32_t h = options.height;
  // The "swapchain" the window would present, and the engine's adaptive-scale target.
  OffscreenFramebuffer output(w, h);
  OffscreenFramebuffer internal(w, h);
  shell::GlOverlayRenderer overlay;

  std::unique_ptr<Pipeline> pipeline =
      make_pipeline(kind, options, data, clock, audio.source.get(), kSelftestSeed);
  shell::Controller controller(options.fullscreen);
  controller.set_viewport(selftest_viewport(options));
  controller.set_audio_label(audio.label);
  controller.set_audio_banner(audio.banner);
  controller.bind_director(&pipeline->session->director());
  Script script(controller, report, options.fullscreen);

  double last_ms = 0.0;
  for (std::uint32_t i = 0; i < options.frames; ++i) {
    script.before_frame(i);
    const auto start = std::chrono::steady_clock::now();
    const bool covered = controller.visual_covered();
    if (covered) {
      pipeline->session->tick_covered();
    } else {
      pipeline->session->tick({internal.target().framebuffer, w, h}, last_ms);
      const app::Dimensions dims = pipeline->session->director().internal_dimensions(w, h);
      shell::GlCompositor::blit(internal.target().framebuffer, dims.width, dims.height,
                                output.target().framebuffer, w, h);
    }
    const std::uint64_t draw_calls = overlay.stats().draw_calls;
    const ui::UiState& state = controller.state();
    if (state.has_content()) {
      overlay.set_frame({output.target().framebuffer, w, h}, controller.revision());
      overlay.render_overlay(state, controller.viewport(), controller.input_mode());
    }
    const bool drawn = overlay.stats().draw_calls > draw_calls;
    shell::GlCompositor::finish();
    const double ms = Ms(std::chrono::steady_clock::now() - start).count();
    last_ms = covered ? 0.0 : ms;
    adapters::render_gl::ImageBuffer pixels = output.read_pixels();
    const bool non_black = !pixels.is_all_black();
    if (is_screenshot_frame(options, i)) {
      save_screenshot(*options.screenshot, std::move(pixels));
    }
    controller.set_frame_stats(60.0F, pipeline->session->director().latest_resolution().scale);
    script.after_frame(drawn, non_black, ms);
  }
  script.finish(*pipeline);
  // Engines free GL objects, so they go before the context.
  controller.bind_director(nullptr);
  pipeline.reset();
}
#endif

} // namespace

int run_selftest(const DesktopCliOptions& options) {
  shell::SelftestReport report;
  report.version = shell::build_version();
  report.width = options.width;
  report.height = options.height;
  report.frames_requested = options.frames;

  AudioSetup audio = make_audio(options);
  report.audio_source = audio.id;
  std::string engine_error;
  const std::optional<EngineKind> kind = resolve_engine(options.engine, engine_error);
  report.engine = kind ? std::string(engine_kind_name(*kind)) : std::string("unavailable");

  if (!audio.error.empty()) {
    report.error = audio.error;
  } else if (!kind) {
    report.error = engine_error;
  } else {
    try {
      std::optional<TemporaryDirectory> temporary;
      UserDataPaths data;
      if (!options.import_paths.empty()) {
        const auto parent = std::filesystem::temp_directory_path();
        std::error_code ec;
        temporary.emplace(parent, "spectrae-selftest-", ec);
        if (ec) {
          throw std::runtime_error("could not create the selftest import directory: " +
                                   ec.message());
        }
        data.imported_dir = temporary->path() / "imported";
        const auto result =
            adapters::preset_manifest::import_preset_paths(data.imported_dir, options.import_paths);
        std::cout << "spectrae_desktop: " << shell::import_message(result, ui::Language::English)
                  << "\n";
      }
      bool software = *kind == EngineKind::None;
#if SPECTRAE_DESKTOP_HAS_GL
      if (!software) {
        try {
          run_gl(options, data, *kind, audio, report);
        } catch (const GlUnavailable& e) {
          // Windows CI runners have no OpenGL 3.3 driver. An explicitly requested engine still
          // fails.
          if (options.engine != EngineChoice::Auto) {
            throw;
          }
          std::cerr << "spectrae_desktop: " << e.what() << "; running the software selftest\n";
          report.engine = engine_kind_name(EngineKind::None);
          software = true;
        }
      }
#endif
      if (software) {
        run_software(options, audio, report);
      }
    } catch (const std::exception& e) {
      report.error = e.what();
    }
  }

  const bool passed = shell::evaluate_selftest(report);
  std::error_code ec;
  if (options.out.has_parent_path()) {
    std::filesystem::create_directories(options.out.parent_path(), ec);
  }
  std::ofstream file(options.out);
  file << shell::selftest_json(report);
  if (!file) {
    std::cerr << "spectrae_desktop: cannot write " << options.out.string() << "\n";
    return 1;
  }

  std::cout << std::format("desktop selftest: {} (engine={}, frames={}/{}, p50={:.2f}ms, "
                           "p95={:.2f}ms, scale={:.3f})\n",
                           passed ? "pass" : "fail", report.engine, report.frames_rendered,
                           report.frames_requested, report.timing.p50_ms, report.timing.p95_ms,
                           report.final_scale);
  std::cout << "report: " << options.out.string() << "\n";
  for (std::size_t i = 0; i < report.failures.size() && i < 6; ++i) {
    std::cout << "  - " << report.failures[i] << "\n";
  }
  return passed ? 0 : 1;
}

} // namespace spectrae::hosts::desktop
