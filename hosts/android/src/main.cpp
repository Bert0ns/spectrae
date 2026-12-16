// Spectrae Android host: the composition root SpectraeActivity (an SDLActivity) runs on its native
// thread through the SDL3 main callbacks. It owns the GLES 3.0 window and wires the native shader
// engine, the audio that AudioCapture.kt pushes over JNI, and the touch overlay. Kotlin only
// handles permissions, the foreground service, capture, and the JNI bridge.

#define SDL_MAIN_USE_CALLBACKS 1

#include "adapters/audio_android/android_audio_source.hpp"
#include "adapters/engine_native/native_shader_engine.hpp"
#include "adapters/render_gl/headless_egl.hpp"
#include "app/session.hpp"
#include "hosts/android/touch_input.hpp"
#include "hosts/desktop/desktop_controller.hpp"
#include "hosts/desktop/gl_compositor.hpp"
#include "hosts/desktop/host_support.hpp"
#include "hosts/desktop/overlay_layer.hpp"
#include "ports/i_audio_source.hpp"
#include "selftest_driver.hpp"

#include <GLES3/gl3.h>
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <jni.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <exception>
#include <memory>
#include <random>
#include <span>
#include <stdexcept>
#include <string>

namespace {

using spectrae::adapters::audio_android::AndroidAudioSource;
namespace desktop = spectrae::hosts::desktop;
namespace android = spectrae::hosts::android;

constexpr std::uint32_t kSampleRate = 48000; // AudioCapture.kt creates its source with these.
constexpr std::uint32_t kChannels = 2;
constexpr double kOverlayStatsSeconds = 0.5;
constexpr double kLogStatsSeconds = 5.0;
// Longer frame gaps (the app was paused) do not advance the overlay timer or the FPS estimate.
constexpr double kMaxFrameSeconds = 0.25;
constexpr double kMaxInstantFps = 1000.0;
// A fixed preset order, so every selftest run renders the same thing.
constexpr std::uint64_t kSelftestSeed = 39;

// Published by SpectraeActivity once AudioCapture.kt has created it. The activity clears and
// destroys it only after this native thread has ended, so a loaded pointer stays valid.
std::atomic<AndroidAudioSource*> g_audio{nullptr};

// The render side of the capture source; silent until the activity publishes it.
class SharedAudioSource final : public spectrae::ports::IAudioSource {
public:
  [[nodiscard]] spectrae::ports::AudioSourceInfo info() const override {
    return {"android-capture", kSampleRate, kChannels};
  }
  std::size_t read(std::span<float> out) override {
    AndroidAudioSource* source = g_audio.load(std::memory_order_acquire);
    const std::size_t count = source != nullptr ? source->read(out) : 0U;
    if (selftest != nullptr) {
      selftest->add_audio(out.first(count), kChannels);
    }
    return count;
  }

  android::Selftest* selftest = nullptr; // Tallies what the renderer hears.
};

struct App {
  SDL_Window* window = nullptr;
  SDL_GLContext gl = nullptr;

  desktop::SteadyClock clock;
  SharedAudioSource audio;
  desktop::DesktopController controller{true};
  android::TouchTracker touch;
  desktop::OverlayLayer overlay;

  // GL objects: built and destroyed with the context current. The session goes before the engine.
  std::unique_ptr<desktop::GlCompositor> compositor;
  std::unique_ptr<spectrae::adapters::render_gl::OffscreenFramebuffer> internal;
  std::unique_ptr<desktop::BuiltinPresetRepository> repository;
  std::unique_ptr<spectrae::adapters::engine_native::NativeShaderEngine> engine;
  std::unique_ptr<spectrae::app::Session> session;
  std::unique_ptr<android::SelftestDriver> selftest; // Null outside `./x hw phone` runs.

  std::uint32_t width = 0;
  std::uint32_t height = 0;
  float density = 1.0F;
  bool paused = false;

  double last_gpu_ms = 0.0;
  std::uint64_t last_frame_ns = 0;
  double smoothed_fps = 60.0;
  double overlay_stats_age = kOverlayStatsSeconds;
  double log_age = 0.0;
  std::uint64_t frames = 0;

  void release_gl() {
    controller.bind_director(nullptr);
    audio.selftest = nullptr;
    selftest.reset();
    session.reset();
    engine.reset();
    repository.reset();
    internal.reset();
    compositor.reset();
  }
};

std::uint64_t random_seed() {
  std::random_device device;
  return (static_cast<std::uint64_t>(device()) << 32U) ^ device();
}

const char* gl_string(GLenum name) {
  const auto* text = reinterpret_cast<const char*>(glGetString(name));
  return text != nullptr ? text : "?";
}

void refresh_viewport(App& app) {
  int pw = 0;
  int ph = 0;
  SDL_GetWindowSizeInPixels(app.window, &pw, &ph);
  const auto w = static_cast<std::uint32_t>(std::max(pw, 1));
  const auto h = static_cast<std::uint32_t>(std::max(ph, 1));
  const float scale = SDL_GetWindowDisplayScale(app.window);
  app.density = (std::isfinite(scale) && scale > 0.0F) ? scale : 1.0F;
  if (w != app.width || h != app.height) {
    // Fold, unfold, rotation, or split screen: the swapchain and internal target follow.
    SDL_Log("spectrae: viewport %ux%u density %.2f", w, h, static_cast<double>(app.density));
    app.width = w;
    app.height = h;
    if (app.internal) {
      app.internal->resize(w, h);
    }
  }
  app.controller.set_viewport(spectrae::ui::Viewport{"android", w, h, app.density, false});
}

// Copies the capture mode into the overlay text: label, and a banner only after a downgrade.
void refresh_audio_status(App& app) {
  AndroidAudioSource* source = g_audio.load(std::memory_order_acquire);
  if (source == nullptr) {
    app.controller.set_audio_label("AUDIO: STARTING");
    app.controller.set_audio_banner({});
    return;
  }
  app.controller.set_audio_label(std::string(source->audio_source_label()));
  app.controller.set_audio_banner(std::string(source->status_banner()));
}

void log_stats(App& app) {
  const spectrae::app::SessionStats stats = app.session->stats();
  const spectrae::core::PresetMetadata* preset = app.session->director().current_preset();
  AndroidAudioSource* source = g_audio.load(std::memory_order_acquire);
  const auto audio =
      source != nullptr ? source->stats() : spectrae::adapters::audio_android::AndroidAudioStats{};
  SDL_Log("spectrae: NativeShaderEngine frames=%llu fps=%.1f viewport=%ux%u scale=%.2f "
          "preset=%s overlay=%d audio=\"%s\" banner=\"%s\" pushed=%llu read=%llu",
          static_cast<unsigned long long>(stats.frames_rendered), app.smoothed_fps, app.width,
          app.height, static_cast<double>(stats.current_scale),
          preset != nullptr ? preset->id.c_str() : "-",
          app.controller.state().overlay_visible ? 1 : 0,
          app.controller.state().audio_source_label.c_str(),
          app.controller.state().audio_status_banner.c_str(),
          static_cast<unsigned long long>(audio.pushed_frames),
          static_cast<unsigned long long>(audio.read_frames));
}

SDL_AppResult render_frame(App& app) {
  const std::uint64_t now = SDL_GetTicksNS();
  double dt = static_cast<double>(now - app.last_frame_ns) * 1e-9;
  const double interval = dt; // Unclamped: a stall is what the selftest has to see.
  app.last_frame_ns = now;
  if (dt > kMaxFrameSeconds) {
    dt = 0.0;
  }
  if (dt > 0.0) {
    // Two frames in the same tick would give a huge instantaneous rate; cap it.
    app.smoothed_fps = app.smoothed_fps * 0.9 + std::min(1.0 / dt, kMaxInstantFps) * 0.1;
  }
  if (app.selftest) {
    app.selftest->test().before_frame(app.controller);
  }
  app.controller.tick(dt);
  refresh_viewport(app);

  app.overlay_stats_age += dt;
  if (app.overlay_stats_age >= kOverlayStatsSeconds) {
    app.overlay_stats_age = 0.0;
    refresh_audio_status(app);
    app.controller.set_frame_stats(static_cast<float>(std::round(app.smoothed_fps)),
                                   app.session->director().latest_resolution().scale);
  }

  const std::uint64_t start = SDL_GetTicksNS();
  const spectrae::ports::RenderTarget target = app.internal->target();
  app.session->tick({target.framebuffer, app.width, app.height}, app.last_gpu_ms);
  const spectrae::app::Dimensions dims =
      app.session->director().internal_dimensions(app.width, app.height);
  app.compositor->blit(target.framebuffer, dims.width, dims.height, 0, app.width, app.height);
  if (app.selftest) {
    app.selftest->sample(app.width, app.height);
  }
  const spectrae::ui::UiState& state = app.controller.state();
  if (state.overlay_visible) {
    const bool changed =
        app.overlay.refresh(state, app.controller.viewport(), app.controller.revision(),
                            spectrae::ui::InputMode::Touch);
    app.compositor->draw_overlay(app.overlay.image(), changed, 0, app.width, app.height);
  }
  desktop::GlCompositor::finish();
  app.last_gpu_ms = static_cast<double>(SDL_GetTicksNS() - start) * 1e-6;
  if (!SDL_GL_SwapWindow(app.window)) {
    SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "spectrae: SDL_GL_SwapWindow: %s", SDL_GetError());
  }
  ++app.frames;

  app.log_age += dt;
  if (app.frames == 1 || app.log_age >= kLogStatsSeconds) {
    app.log_age = 0.0;
    log_stats(app);
  }
  if (app.selftest) {
    const SDL_DisplayMode* mode = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(app.window));
    const bool quit = app.selftest->end_frame(
        {.director = app.session->director(),
         .audio = g_audio.load(std::memory_order_acquire),
         .interval_seconds = interval,
         .render_ms = app.last_gpu_ms,
         .presets_loaded = app.session->stats().presets_loaded,
         .width = app.width,
         .height = app.height,
         .display_hz = mode != nullptr ? static_cast<double>(mode->refresh_rate) : 0.0,
         .overlay_visible = state.overlay_visible});
    return quit ? SDL_APP_SUCCESS : SDL_APP_CONTINUE;
  }
  return SDL_APP_CONTINUE;
}

SDL_AppResult fail(const char* what) {
  SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "spectrae: %s: %s", what, SDL_GetError());
  return SDL_APP_FAILURE;
}

} // namespace

extern "C" JNIEXPORT void JNICALL
Java_io_github_bert0ns_spectrae_SpectraeActivity_nativeSetAudioHandle(JNIEnv*, jclass,
                                                                      jlong handle) {
  g_audio.store(reinterpret_cast<AndroidAudioSource*>(static_cast<std::intptr_t>(handle)),
                std::memory_order_release);
}

SDL_AppResult SDL_AppInit(void** appstate, int argc, char* argv[]) {
  // Touches arrive as finger events only, in window-normalized coordinates.
  SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
  if (!SDL_Init(SDL_INIT_VIDEO)) {
    return fail("SDL_Init(VIDEO)");
  }
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
  SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 8);
  SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 8);
  SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 8);
  SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 0); // Opaque surface: nothing behind it shows through.
  SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
  SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 0);
  SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);

  auto app = std::make_unique<App>();
  // Fullscreen is immersive sticky mode on Android; resizable lets SDL follow every orientation
  // and the foldable's cover and main displays.
  app->window = SDL_CreateWindow("Spectrae", 1280, 720,
                                 SDL_WINDOW_FULLSCREEN | SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE |
                                     SDL_WINDOW_HIGH_PIXEL_DENSITY);
  if (app->window == nullptr) {
    return fail("SDL_CreateWindow");
  }
  app->gl = SDL_GL_CreateContext(app->window);
  if (app->gl == nullptr) {
    SDL_DestroyWindow(app->window);
    return fail("SDL_GL_CreateContext (GLES 3.0)");
  }
  SDL_GL_MakeCurrent(app->window, app->gl);
  SDL_GL_SetSwapInterval(1);
  SDL_DisableScreenSaver();
  SDL_Log("spectrae: GL_VERSION=\"%s\" GL_RENDERER=\"%s\"", gl_string(GL_VERSION),
          gl_string(GL_RENDERER));

  try {
    // Parsed first, so a startup failure still reaches the report.
    app->selftest = android::SelftestDriver::from_args(argc, argv);
    refresh_viewport(*app);
    app->compositor = std::make_unique<desktop::GlCompositor>();
    app->internal = std::make_unique<spectrae::adapters::render_gl::OffscreenFramebuffer>(
        app->width, app->height);
    app->repository =
        std::make_unique<desktop::BuiltinPresetRepository>(desktop::native_builtin_presets());
    app->engine = std::make_unique<spectrae::adapters::engine_native::NativeShaderEngine>();
    spectrae::app::DirectorConfig config;
    config.seed = app->selftest ? kSelftestSeed : random_seed();
    app->audio.selftest = app->selftest ? &app->selftest->test() : nullptr;
    app->session =
        std::make_unique<spectrae::app::Session>(app->clock, &app->audio, app->engine.get(),
                                                 app->repository.get(), nullptr, nullptr, config);
    if (!app->session->start()) {
      throw std::runtime_error("no playable preset");
    }
    app->controller.set_input_mode(spectrae::ui::InputMode::Touch);
    app->controller.bind_director(&app->session->director());
    refresh_audio_status(*app);
  } catch (const std::exception& e) {
    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "spectrae: init failed: %s", e.what());
    if (app->selftest) {
      app->selftest->fail(std::string("init failed: ") + e.what());
    }
    app->release_gl();
    SDL_GL_DestroyContext(app->gl);
    SDL_DestroyWindow(app->window);
    return SDL_APP_FAILURE;
  }
  app->last_frame_ns = SDL_GetTicksNS();
  *appstate = app.release();
  return SDL_APP_CONTINUE;
}

SDL_AppResult SDL_AppEvent(void* appstate, SDL_Event* event) {
  App& app = *static_cast<App*>(appstate);
  desktop::HostRequest request = desktop::HostRequest::None;
  // Stray input must not change what a selftest run renders.
  if (app.selftest && (event->type == SDL_EVENT_FINGER_DOWN || event->type == SDL_EVENT_FINGER_UP ||
                       event->type == SDL_EVENT_KEY_DOWN)) {
    return SDL_APP_CONTINUE;
  }
  switch (event->type) {
  case SDL_EVENT_QUIT:
  case SDL_EVENT_TERMINATING:
    return SDL_APP_SUCCESS;
  case SDL_EVENT_WILL_ENTER_BACKGROUND:
    app.paused = true;
    app.touch.cancel();
    break;
  case SDL_EVENT_DID_ENTER_FOREGROUND:
    app.paused = false;
    app.last_frame_ns = SDL_GetTicksNS();
    break;
  case SDL_EVENT_FINGER_DOWN:
    app.touch.down(event->tfinger.fingerID,
                   {event->tfinger.x * static_cast<float>(app.width),
                    event->tfinger.y * static_cast<float>(app.height)},
                   event->tfinger.timestamp);
    break;
  case SDL_EVENT_FINGER_UP: {
    const android::TouchPoint at{event->tfinger.x * static_cast<float>(app.width),
                                 event->tfinger.y * static_cast<float>(app.height)};
    if (const auto gesture =
            app.touch.up(event->tfinger.fingerID, at, event->tfinger.timestamp, app.density)) {
      request = android::apply_gesture(app.controller, *gesture, at);
    }
    break;
  }
  case SDL_EVENT_FINGER_CANCELED:
    app.touch.cancel();
    break;
  case SDL_EVENT_KEY_DOWN:
    // Back closes the drawer, then hides the overlay, then leaves the app.
    if (event->key.key == SDLK_AC_BACK || event->key.key == SDLK_ESCAPE) {
      request = app.controller.handle_key(desktop::Key::Escape);
    }
    break;
  default:
    break;
  }
  return request == desktop::HostRequest::Quit ? SDL_APP_SUCCESS : SDL_APP_CONTINUE;
}

SDL_AppResult SDL_AppIterate(void* appstate) {
  App& app = *static_cast<App*>(appstate);
  if (app.paused) {
    SDL_Delay(16);
    return SDL_APP_CONTINUE;
  }
  try {
    return render_frame(app);
  } catch (const std::exception& e) {
    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "spectrae: frame failed: %s", e.what());
    if (app.selftest) {
      app.selftest->fail(std::string("frame failed: ") + e.what());
    }
    return SDL_APP_FAILURE;
  }
}

void SDL_AppQuit(void* appstate, SDL_AppResult result) {
  auto* app = static_cast<App*>(appstate);
  if (app == nullptr) {
    return;
  }
  SDL_Log("spectrae: quit (result %d) after %llu frames", static_cast<int>(result),
          static_cast<unsigned long long>(app->frames));
  SDL_GL_MakeCurrent(app->window, app->gl);
  const bool selftest = app->selftest != nullptr;
  app->release_gl();
  SDL_GL_DestroyContext(app->gl);
  SDL_DestroyWindow(app->window);
  delete app;
  if (selftest) {
    SDL_Log("spectrae-selftest: exit result=%s", result == SDL_APP_SUCCESS ? "clean" : "failure");
  }
}
