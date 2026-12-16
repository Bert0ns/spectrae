// Spectrae desktop host: composition root for the SDL3 window, the GL visualizer pipeline, live
// audio capture, and the overlay UI. Pure control logic lives in spectrae_desktop_lib.

#include "hosts/desktop/desktop_cli.hpp"
#include "hosts/desktop/desktop_controller.hpp"
#include "hosts/desktop/host_support.hpp"
#include "hosts/desktop/overlay_layer.hpp"
#include "modes.hpp"
#include "runtime.hpp"

#include "ui/layout.hpp"
#include "ui/software_raster.hpp"

#if SPECTRAE_DESKTOP_HAS_GL
#include "adapters/render_gl/headless_egl.hpp"
#include "hosts/desktop/gl_compositor.hpp"
#endif

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <iostream>
#include <memory>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace spectrae::hosts::desktop {
namespace {

constexpr double kStatsIntervalSeconds = 0.5;
constexpr double kMaxInstantFps = 1000.0;

std::optional<Key> map_key(SDL_Keycode key) {
  switch (key) {
  case SDLK_F:
    return Key::F;
  case SDLK_F11:
    return Key::F11;
  case SDLK_H:
    return Key::H;
  case SDLK_SPACE:
    return Key::Space;
  case SDLK_TAB:
    return Key::Tab;
  case SDLK_ESCAPE:
    return Key::Escape;
  case SDLK_Q:
    return Key::Q;
  case SDLK_RIGHT:
    return Key::Right;
  case SDLK_N:
    return Key::N;
  case SDLK_LEFT:
    return Key::Left;
  case SDLK_P:
    return Key::P;
  case SDLK_L:
    return Key::L;
  case SDLK_V:
    return Key::V;
  case SDLK_B:
    return Key::B;
  case SDLK_D:
    return Key::D;
  case SDLK_E:
    return Key::E;
  case SDLK_I:
    return Key::I;
  default:
    return std::nullopt;
  }
}

// Holding a preset key repeats it; every other key acts once per press.
bool repeats(Key key) {
  return key == Key::Right || key == Key::Left || key == Key::N || key == Key::P;
}

struct WindowSize {
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  float density = 1.0F;
};

WindowSize window_size(SDL_Window* window) {
  int pw = 0;
  int ph = 0;
  SDL_GetWindowSizeInPixels(window, &pw, &ph);
  int w = 0;
  int h = 0;
  SDL_GetWindowSize(window, &w, &h);
  WindowSize size;
  size.width = static_cast<std::uint32_t>(std::max(pw, 1));
  size.height = static_cast<std::uint32_t>(std::max(ph, 1));
  size.density = (w > 0) ? static_cast<float>(pw) / static_cast<float>(w) : 1.0F;
  return size;
}

// Input and frame pacing shared by the GL and software presentation paths.
class WindowLoop {
public:
  WindowLoop(SDL_Window* window, const DesktopCliOptions& options, DesktopController& controller)
      : window_(window), options_(options), controller_(controller) {}

  // Drains SDL events. Returns false when the host should quit.
  bool pump(bool& toggle_engine) {
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
      HostRequest request = HostRequest::None;
      switch (event.type) {
      case SDL_EVENT_QUIT:
      case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
        return false;
      case SDL_EVENT_KEY_DOWN:
        if (const std::optional<Key> key = map_key(event.key.key)) {
          if (!event.key.repeat || repeats(*key)) {
            request = controller_.handle_key(*key);
          }
        }
        break;
      case SDL_EVENT_MOUSE_BUTTON_DOWN:
        if (event.button.button == SDL_BUTTON_LEFT) {
          const float density = window_size(window_).density;
          request =
              controller_.handle_pointer_click(event.button.x * density, event.button.y * density);
        }
        break;
      case SDL_EVENT_MOUSE_MOTION:
        controller_.handle_pointer_motion();
        break;
      case SDL_EVENT_MOUSE_WHEEL:
        if (controller_.state().preset_drawer_open && event.wheel.y != 0.0F) {
          const ui::LayoutResult layout = ui::compute_layout(
              controller_.state(), controller_.viewport(), controller_.input_mode());
          const float fallback_step = 62.0F * window_size(window_).density;
          const float step = layout.drawer_scroll.item_stride > 0.0F
                                 ? layout.drawer_scroll.item_stride
                                 : fallback_step;
          controller_.scroll_drawer(-event.wheel.y * step);
        }
        break;
      case SDL_EVENT_WINDOW_ENTER_FULLSCREEN:
        controller_.set_fullscreen(true);
        break;
      case SDL_EVENT_WINDOW_LEAVE_FULLSCREEN:
        controller_.set_fullscreen(false);
        break;
      default:
        break;
      }
      switch (request) {
      case HostRequest::Quit:
        return false;
      case HostRequest::ApplyFullscreen:
        SDL_SetWindowFullscreen(window_, controller_.state().fullscreen);
        break;
      case HostRequest::ToggleEngine:
        toggle_engine = true;
        break;
      case HostRequest::None:
        break;
      }
    }
    return true;
  }

  // Advances overlay timing, updates the viewport, and shows the cursor only with the overlay.
  WindowSize begin_frame() {
    const auto now = std::chrono::steady_clock::now();
    const double dt = std::clamp(std::chrono::duration<double>(now - last_frame_).count(), 0.0,
                                 SteadyClock::kMaxDeltaSeconds);
    last_frame_ = now;
    if (dt > 0.0) {
      const double instant_fps = std::min(1.0 / dt, kMaxInstantFps);
      smoothed_fps_ = smoothed_fps_ * 0.9 + instant_fps * 0.1;
    }
    controller_.tick(dt);

    const WindowSize size = window_size(window_);
    controller_.set_viewport(ui::Viewport{"desktop", size.width, size.height, size.density, false});
    const bool show_cursor = controller_.state().overlay_visible || !controller_.state().fullscreen;
    if (show_cursor != cursor_visible_) {
      if (show_cursor) {
        SDL_ShowCursor();
      } else {
        SDL_HideCursor();
      }
      cursor_visible_ = show_cursor;
    }
    return size;
  }

  // Throttles the FPS / scale readout so the overlay is not re-rasterized every frame.
  void end_frame(float scale) {
    ++frames_;
    const auto now = std::chrono::steady_clock::now();
    if (frames_ == 1 ||
        std::chrono::duration<double>(now - last_stats_).count() >= kStatsIntervalSeconds) {
      last_stats_ = now;
      controller_.set_frame_stats(static_cast<float>(std::round(smoothed_fps_)), scale);
    }
  }

  // --frames in window mode quits after that many frames (smoke tests on a real display).
  [[nodiscard]] bool frame_limit_reached() const {
    return options_.frames_given && frames_ >= options_.frames;
  }

private:
  SDL_Window* window_;
  const DesktopCliOptions& options_;
  DesktopController& controller_;
  std::chrono::steady_clock::time_point last_frame_ = std::chrono::steady_clock::now();
  double smoothed_fps_ = 60.0;
  std::chrono::steady_clock::time_point last_stats_ = last_frame_;
  std::uint64_t frames_ = 0;
  bool cursor_visible_ = true;
};

struct SdlSession {
  bool ok = false;
  SdlSession() {
#if defined(__linux__)
    // GLES through EGL on X11 too, so libGLESv2 entry points match the current context.
    SDL_SetHint(SDL_HINT_VIDEO_FORCE_EGL, "1");
#endif
    ok = SDL_Init(SDL_INIT_VIDEO);
  }
  ~SdlSession() {
    SDL_Quit();
  }
  SdlSession(const SdlSession&) = delete;
  SdlSession& operator=(const SdlSession&) = delete;
};

std::uint64_t random_seed() {
  std::random_device device;
  return (static_cast<std::uint64_t>(device()) << 32U) ^ device();
}

int fail(std::string_view what) {
  std::cerr << "spectrae_desktop: " << what << ": " << SDL_GetError() << "\n";
  return 1;
}

SDL_WindowFlags window_flags(const DesktopCliOptions& options, SDL_WindowFlags extra) {
  SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | extra;
  if (options.fullscreen) {
    flags |= SDL_WINDOW_FULLSCREEN;
  }
  return flags;
}

#if SPECTRAE_DESKTOP_HAS_GL
int run_window_gl(const DesktopCliOptions& options, EngineKind kind, AudioSetup& audio) {
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
  SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
  const int width = static_cast<int>(effective_window_width(options));
  const int height = static_cast<int>(effective_window_height(options));
  SDL_Window* window =
      SDL_CreateWindow("Spectrae", width, height, window_flags(options, SDL_WINDOW_OPENGL));
  if (window == nullptr) {
    return fail("SDL_CreateWindow");
  }
  SDL_GLContext gl = SDL_GL_CreateContext(window);
  if (gl == nullptr) {
    SDL_DestroyWindow(window);
    return fail("SDL_GL_CreateContext (GLES 3.0)");
  }
  SDL_GL_MakeCurrent(window, gl);
  SDL_GL_SetSwapInterval(1);

  int exit_code = 0;
  try {
    const std::uint64_t seed = random_seed();
    DesktopController controller(options.fullscreen);
    controller.set_audio_label(audio.label);
    controller.set_audio_banner(audio.banner);
    WindowLoop loop(window, options, controller);
    WindowSize size = window_size(window);
    adapters::render_gl::OffscreenFramebuffer internal(size.width, size.height);
    GlCompositor compositor;
    GpuFrameTimer gpu_timer;
    FrameCostTracker frame_cost;
    OverlayLayer overlay;
    // Each engine stack is built on first use and then kept warm with its own clock (paused while
    // hidden), so switching engines never rebuilds projectM or recompiles its shaders.
    std::array<SteadyClock, 2> clocks;
    std::array<std::unique_ptr<Pipeline>, 2> pipelines;
    const auto slot = [](EngineKind k) -> std::size_t { return k == EngineKind::ProjectM ? 0 : 1; };
    pipelines[slot(kind)] =
        make_pipeline(kind, options, clocks[slot(kind)], audio.source.get(), seed);
    Pipeline* pipeline = pipelines[slot(kind)].get();
    controller.bind_director(&pipeline->session->director());

    double frame_cost_ms = 0.0;
    bool running = true;
    while (running && !loop.frame_limit_reached()) {
      bool toggle_engine = false;
      running = loop.pump(toggle_engine);
      if (!running) {
        break;
      }
      if (toggle_engine) {
        const EngineKind next = other_engine(pipeline->kind);
        if (next != pipeline->kind) {
          std::unique_ptr<Pipeline>& warm = pipelines[slot(next)];
          if (!warm) {
            warm = make_pipeline(next, options, clocks[slot(next)], audio.source.get(), seed);
          }
          pipeline = warm.get();
          controller.bind_director(&pipeline->session->director());
          // GPU results still in flight measured the other engine.
          gpu_timer.discard_in_flight();
          frame_cost.reset();
          frame_cost_ms = 0.0;
        }
      }
      const WindowSize next_size = loop.begin_frame();
      if (next_size.width != size.width || next_size.height != size.height) {
        size = next_size;
        internal.resize(size.width, size.height);
      }

      // No glFinish: GPU time comes from timer queries read frames later, CPU time from the tick.
      frame_cost.add_gpu_sample(gpu_timer.poll());
      gpu_timer.begin();
      const float scale_before = pipeline->session->director().latest_resolution().scale;
      const auto tick_start = std::chrono::steady_clock::now();
      pipeline->session->tick({internal.target().framebuffer, size.width, size.height},
                              frame_cost_ms);
      const double tick_ms =
          std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tick_start)
              .count();
      const app::Dimensions dims =
          pipeline->session->director().internal_dimensions(size.width, size.height);
      compositor.blit(internal.target().framebuffer, dims.width, dims.height, 0, size.width,
                      size.height);
      const ui::UiState& state = controller.state();
      if (state.overlay_visible) {
        const bool changed = overlay.refresh(state, controller.viewport(), controller.revision());
        compositor.draw_overlay(overlay.image(), changed, 0, size.width, size.height);
      }
      gpu_timer.end();
      frame_cost_ms = frame_cost.cost_ms(tick_ms);
      const float scale = pipeline->session->director().latest_resolution().scale;
      if (scale != scale_before) {
        // Frames still in flight ran at the old scale: fed to the new scale's governor window,
        // heavy ones would trigger a second, cascading step-down.
        gpu_timer.discard_in_flight();
        frame_cost.reset();
        frame_cost_ms = 0.0;
      }
      SDL_GL_SwapWindow(window);
      loop.end_frame(scale);
    }
    controller.bind_director(nullptr);
  } catch (const std::exception& e) {
    std::cerr << "spectrae_desktop: " << e.what() << "\n";
    exit_code = 1;
  }
  SDL_GL_DestroyContext(gl);
  SDL_DestroyWindow(window);
  return exit_code;
}
#endif

// No GL engine: the overlay over a frozen test pattern through SDL_Renderer.
int run_window_software(const DesktopCliOptions& options, AudioSetup& audio) {
  const int width = static_cast<int>(effective_window_width(options));
  const int height = static_cast<int>(effective_window_height(options));
  SDL_Window* window = nullptr;
  SDL_Renderer* renderer = nullptr;
  if (!SDL_CreateWindowAndRenderer("Spectrae", width, height, window_flags(options, 0), &window,
                                   &renderer)) {
    return fail("SDL_CreateWindowAndRenderer");
  }
  SDL_SetRenderVSync(renderer, 1);

  int exit_code = 0;
  SDL_Texture* texture = nullptr;
  try {
    SteadyClock clock;
    DesktopController controller(options.fullscreen);
    controller.set_audio_label(audio.label);
    controller.set_audio_banner(audio.banner);
    WindowLoop loop(window, options, controller);
    std::unique_ptr<Pipeline> pipeline =
        make_pipeline(EngineKind::None, options, clock, audio.source.get(), random_seed());
    controller.bind_director(&pipeline->session->director());

    WindowSize size{};
    ui::RgbaImage base;
    ui::RgbaImage frame;
    std::optional<std::uint64_t> composed_revision;
    bool running = true;
    while (running && !loop.frame_limit_reached()) {
      bool toggle_engine = false;
      running = loop.pump(toggle_engine);
      if (!running) {
        break;
      }
      const WindowSize next_size = loop.begin_frame();
      if (texture == nullptr || next_size.width != size.width || next_size.height != size.height) {
        size = next_size;
        if (texture != nullptr) {
          SDL_DestroyTexture(texture);
        }
        texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING,
                                    static_cast<int>(size.width), static_cast<int>(size.height));
        if (texture == nullptr) {
          throw std::runtime_error(std::string("SDL_CreateTexture: ") + SDL_GetError());
        }
        base = ui::make_test_pattern(size.width, size.height);
        composed_revision.reset();
      }
      pipeline->session->tick({0, size.width, size.height});
      if (composed_revision != controller.revision()) {
        frame = base;
        if (controller.state().overlay_visible) {
          ui::SoftwareOverlayRenderer overlay(frame);
          overlay.render_overlay(controller.state(), controller.viewport(), ui::InputMode::Pointer);
        }
        SDL_UpdateTexture(texture, nullptr, frame.rgba.data(), static_cast<int>(size.width * 4U));
        composed_revision = controller.revision();
      }
      SDL_RenderClear(renderer);
      SDL_RenderTexture(renderer, texture, nullptr, nullptr);
      SDL_RenderPresent(renderer);
      loop.end_frame(1.0F);
    }
  } catch (const std::exception& e) {
    std::cerr << "spectrae_desktop: " << e.what() << "\n";
    exit_code = 1;
  }
  if (texture != nullptr) {
    SDL_DestroyTexture(texture);
  }
  SDL_DestroyRenderer(renderer);
  SDL_DestroyWindow(window);
  return exit_code;
}

} // namespace

int run_window(const DesktopCliOptions& options) {
  AudioSetup audio = make_audio(options);
  if (!audio.error.empty()) {
    std::cerr << "spectrae_desktop: " << audio.error << "\n";
    return 2;
  }
  std::string engine_error;
  const std::optional<EngineKind> kind = resolve_engine(options.engine, engine_error);
  if (!kind) {
    std::cerr << "spectrae_desktop: " << engine_error << "\n";
    return 2;
  }
  SdlSession sdl;
  if (!sdl.ok) {
    return fail("SDL_Init(VIDEO)");
  }
#if SPECTRAE_DESKTOP_HAS_GL
  if (*kind != EngineKind::None) {
    return run_window_gl(options, *kind, audio);
  }
#endif
  return run_window_software(options, audio);
}

} // namespace spectrae::hosts::desktop

int main(int argc, char** argv) {
  using namespace spectrae::hosts::desktop;
  std::vector<std::string_view> args;
  for (int i = 1; i < argc; ++i) {
    args.emplace_back(argv[i]);
  }
  const CliParseResult parsed = parse_cli(args);
  if (!parsed.options) {
    std::cerr << "spectrae_desktop: " << parsed.error << "\n" << usage_text();
    return 2;
  }
  if (parsed.options->show_help) {
    std::cout << usage_text();
    return 0;
  }
  return parsed.options->selftest ? run_selftest(*parsed.options) : run_window(*parsed.options);
}
