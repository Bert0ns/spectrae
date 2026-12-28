// Spectrae desktop host: composition root for the SDL3 window, the GL visualizer pipeline, live
// audio capture, and the overlay UI. Pure control logic lives in spectrae_desktop_lib.

#include "adapters/preset_manifest/preset_import_export.hpp"
#include "app/frame_pacer.hpp"
#include "console.hpp"
#include "hosts/desktop/app_info.hpp"
#include "hosts/desktop/desktop_cli.hpp"
#include "hosts/desktop/desktop_controller.hpp"
#include "hosts/desktop/host_support.hpp"
#include "hosts/desktop/overlay_layer.hpp"
#include "hosts/desktop/settings_keeper.hpp"
#include "hosts/desktop/system_language.hpp"
#include "hosts/desktop/transfer_message.hpp"
#include "hosts/desktop/visual_recovery.hpp"
#include "modes.hpp"
#include "runtime.hpp"
#include "sdl_session.hpp"

#include "ui/layout.hpp"
#include "ui/software_raster.hpp"

#if SPECTRAE_DESKTOP_HAS_GL
#include "adapters/render_gl/image_buffer.hpp"
#include "adapters/render_gl/offscreen_framebuffer.hpp"
#include "gl_window.hpp"
#include "hosts/desktop/gl_compositor.hpp"
#include "hosts/desktop/gl_overlay_renderer.hpp"
#include "hosts/desktop/thumbnail_capturer.hpp"
#include "spectrae_gl/gl.hpp"
#endif

#ifdef _WIN32
#include "adapters/media_windows/windows_media_control.hpp"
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
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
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
  case SDLK_M:
    return Key::M;
  case SDLK_S:
    return Key::S;
  case SDLK_Z:
    return Key::Z;
  case SDLK_UP:
    return Key::Up;
  case SDLK_DOWN:
    return Key::Down;
  case SDLK_RETURN:
  case SDLK_KP_ENTER:
    return Key::Enter;
  default:
    return std::nullopt;
  }
}

// Holding a preset key repeats it, and so does holding an arrow that moves the focus in a sheet.
// Every other key acts once per press.
bool repeats(Key key, ui::UiScreen screen) {
  return key == Key::Right || key == Key::Left || key == Key::N || key == Key::P ||
         ((key == Key::Up || key == Key::Down) && ui::is_sheet(screen));
}

struct WindowSize {
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  float density = 1.0F;
  ui::Insets insets{};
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
  SDL_Rect safe{};
  if (SDL_GetWindowSafeArea(window, &safe)) {
    size.insets = ui::safe_area_insets(w, h, safe.x, safe.y, safe.w, safe.h, size.density);
  }
  return size;
}

struct PendingDialogs {
  std::mutex mutex;
  std::vector<std::filesystem::path> import_paths;
  std::optional<std::filesystem::path> export_path;
};

void SDLCALL on_open_dialog_done(void* userdata, const char* const* filelist, int /*filter*/) {
  auto* pending = static_cast<PendingDialogs*>(userdata);
  if (pending == nullptr || filelist == nullptr) {
    return;
  }
  const std::lock_guard lock(pending->mutex);
  for (const char* const* p = filelist; *p != nullptr; ++p) {
    if (**p != '\0') {
      pending->import_paths.emplace_back(std::u8string(reinterpret_cast<const char8_t*>(*p)));
    }
  }
}

void SDLCALL on_save_dialog_done(void* userdata, const char* const* filelist, int /*filter*/) {
  auto* pending = static_cast<PendingDialogs*>(userdata);
  if (pending == nullptr || filelist == nullptr || filelist[0] == nullptr || *filelist[0] == '\0') {
    return;
  }
  const std::lock_guard lock(pending->mutex);
  pending->export_path =
      std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(filelist[0])));
}

struct FileFilters {
  std::array<SDL_DialogFileFilter, 2> open;
  SDL_DialogFileFilter save;
};

// Static, because a file dialog reads its filters after the call that opens it returned.
const FileFilters& file_filters(ui::Language language) {
  static constexpr auto make = [](ui::Language l) {
    return FileFilters{.open = {{{ui::words::kVisualFiles.in(l).data(), "milk;zip"},
                                 {ui::words::kAllFiles.in(l).data(), "*"}}},
                       .save = {ui::words::kZipFiles.in(l).data(), "zip"}};
  };
  static constexpr FileFilters kEnglish = make(ui::Language::English);
  static constexpr FileFilters kItalian = make(ui::Language::Italian);
  return language == ui::Language::Italian ? kItalian : kEnglish;
}

// Asks the driver for v-sync on or off, and returns what it does from then on.
using ApplyVsync = std::function<bool(bool)>;

// Input and frame pacing shared by the GL and software presentation paths.
class WindowLoop {
public:
  WindowLoop(SDL_Window* window, const DesktopCliOptions& options, DesktopController& controller,
             SettingsKeeper& keeper, ApplyVsync apply_vsync, DemoAudioSource* demo_audio = nullptr,
             std::string live_audio_label = {})
      : window_(window), options_(options), controller_(controller), keeper_(keeper),
        apply_vsync_(std::move(apply_vsync)), demo_audio_(demo_audio),
        live_audio_label_(std::move(live_audio_label)),
        pending_dialogs_(std::make_shared<PendingDialogs>()) {}

  std::vector<std::filesystem::path> take_pending_imports() {
    const std::lock_guard lock(pending_dialogs_->mutex);
    std::vector<std::filesystem::path> out;
    out.swap(pending_dialogs_->import_paths);
    return out;
  }

  std::optional<std::filesystem::path> take_pending_export() {
    const std::lock_guard lock(pending_dialogs_->mutex);
    std::optional<std::filesystem::path> out = std::move(pending_dialogs_->export_path);
    pending_dialogs_->export_path.reset();
    return out;
  }

  [[nodiscard]] double last_dt() const noexcept {
    return last_dt_;
  }

  // Drains SDL events. Returns false when the host should quit.
  bool pump() {
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
      if (options_.screensaver && quits_screensaver(event)) {
        return false;
      }
      HostRequest request = HostRequest::None;
      switch (event.type) {
      case SDL_EVENT_QUIT:
      case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
        return false;
      case SDL_EVENT_KEY_DOWN:
        if (const std::optional<Key> key = map_key(event.key.key)) {
          if (!event.key.repeat || repeats(*key, controller_.state().screen)) {
            request = controller_.handle_key(*key);
          }
        }
        break;
      case SDL_EVENT_MOUSE_BUTTON_DOWN:
        if (event.button.button == SDL_BUTTON_LEFT) {
          const float density = window_size(window_).density;
          const float mx = event.button.x * density;
          const float my = event.button.y * density;
          if (controller_.is_point_in_settings_slider(mx, my)) {
            dragging_slider_ = true;
            controller_.set_bass_slider_at(mx);
          } else {
            request = controller_.handle_pointer_click(mx, my);
          }
        }
        break;
      case SDL_EVENT_MOUSE_BUTTON_UP:
        if (event.button.button == SDL_BUTTON_LEFT) {
          dragging_slider_ = false;
        }
        break;
      case SDL_EVENT_MOUSE_MOTION: {
        const float density = window_size(window_).density;
        const float mx = event.motion.x * density;
        const float my = event.motion.y * density;
        if (dragging_slider_) {
          controller_.set_bass_slider_at(mx);
        } else {
          controller_.handle_pointer_motion(mx, my);
        }
        break;
      }
      case SDL_EVENT_WINDOW_MOUSE_LEAVE:
        dragging_slider_ = false;
        controller_.handle_pointer_motion(-1.0F, -1.0F);
        break;
      case SDL_EVENT_MOUSE_WHEEL:
        if (controller_.state().screen == ui::UiScreen::Library) {
          const ui::LayoutResult layout = ui::compute_layout(
              controller_.state(), controller_.viewport(), controller_.input_mode());
          const float density = window_size(window_).density;
          const float mx = event.wheel.mouse_x * density;
          const float my = event.wheel.mouse_y * density;
          const ui::Rect& chips = layout.library_scroll.chips_rect;
          const bool in_chips =
              mx >= chips.x && my >= chips.y && mx < chips.x + chips.w && my < chips.y + chips.h;
          if (event.wheel.x != 0.0F) {
            controller_.scroll_library_chips(event.wheel.x * 64.0F * density);
          } else if (event.wheel.y != 0.0F && in_chips) {
            controller_.scroll_library_chips(-event.wheel.y * 64.0F * density);
          } else if (event.wheel.y != 0.0F) {
            const float fallback_step = 120.0F * density;
            const float step = layout.library_scroll.row_stride > 0.0F
                                   ? layout.library_scroll.row_stride * 0.5F
                                   : fallback_step;
            controller_.scroll_library(-event.wheel.y * step);
          }
        } else if (event.wheel.y != 0.0F) { // Lists of rows and licenses; ignored elsewhere.
          const ui::LayoutResult layout = ui::compute_layout(
              controller_.state(), controller_.viewport(), controller_.input_mode());
          const float density = window_size(window_).density;
          const float step = layout.settings_scroll.item_stride > 0.0F
                                 ? layout.settings_scroll.item_stride
                                 : 64.0F * density;
          controller_.scroll_settings(-event.wheel.y * step);
        }
        break;
      case SDL_EVENT_LOCALE_CHANGED:
        controller_.set_language(system_language());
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
      case HostRequest::StartDemoBeat:
        if (demo_audio_ != nullptr) {
          demo_audio_->set_demo(true);
        }
        controller_.set_audio_label("AUDIO: SYNTHETIC");
        break;
      case HostRequest::UseDevice:
      case HostRequest::UseMicrophone:
      case HostRequest::LeaveDemoBeat:
        if (demo_audio_ != nullptr) {
          demo_audio_->set_demo(false);
        }
        if (!live_audio_label_.empty()) {
          controller_.set_audio_label(live_audio_label_);
        }
        break;
      case HostRequest::ImportVisuals: {
        const FileFilters& filters = file_filters(controller_.state().language);
        SDL_ShowOpenFileDialog(&on_open_dialog_done, pending_dialogs_.get(), window_,
                               filters.open.data(), static_cast<int>(filters.open.size()), nullptr,
                               true);
        break;
      }
      case HostRequest::ExportLiked: {
        SDL_ShowSaveFileDialog(&on_save_dialog_done, pending_dialogs_.get(), window_,
                               &file_filters(controller_.state().language).save, 1,
                               "spectrae-liked.zip");
        break;
      }
      case HostRequest::OpenSourceCode:
      case HostRequest::OpenPrivacyPolicy:
        if (!SDL_OpenURL(request == HostRequest::OpenSourceCode ? ui::kSourceUrl.data()
                                                                : ui::kPrivacyPolicyUrl.data())) {
          controller_.show_status_message(ui::words::kNoBrowser);
        }
        break;
      case HostRequest::RequestAudioPermission:
      case HostRequest::AllowAudioAccess:
      case HostRequest::None:
        break;
      }
    }
    return true;
  }

  // Advances overlay timing, updates the viewport, and shows the cursor only with something to
  // click.
  WindowSize begin_frame() {
    const auto now = std::chrono::steady_clock::now();
    const double dt = std::clamp(std::chrono::duration<double>(now - last_frame_).count(), 0.0,
                                 SteadyClock::kMaxDeltaSeconds);
    last_frame_ = now;
    last_dt_ = dt;
    if (dt > 0.0) {
      const double instant_fps = std::min(1.0 / dt, kMaxInstantFps);
      smoothed_fps_ = smoothed_fps_ * 0.9 + instant_fps * 0.1;
    }
    controller_.tick(dt);
    keeper_.update(controller_.settings());
    keeper_.tick(dt);
    if (const bool wanted = controller_.settings().vsync; wanted != vsync_wanted_) {
      vsync_wanted_ = wanted;
      vsync_in_use_ = apply_vsync_(wanted);
      controller_.set_vsync_in_use(vsync_in_use_);
      if (vsync_in_use_ != wanted) {
        std::cerr << "spectrae_desktop: the graphics driver keeps v-sync "
                  << (vsync_in_use_ ? "on" : "off") << "\n";
      }
    }

    const WindowSize size = window_size(window_);
    controller_.set_viewport(ui::Viewport{.name = "desktop",
                                          .width = size.width,
                                          .height = size.height,
                                          .density_scale = size.density,
                                          .insets = size.insets});
    const ui::UiState& state = controller_.state();
    const bool show_cursor =
        !options_.screensaver &&
        (state.overlay_visible() || ui::offers_undo(state.message) || !state.fullscreen);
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

  // Call after the frame is presented. Throttles the FPS / scale readout so the overlay is not
  // re-rasterized every frame, and sleeps for the frame limit: outside every measured part of the
  // frame, and right before the next pump(), so input is never older than the frame it changes.
  void end_frame(float scale) {
    ++frames_;
    const auto now = std::chrono::steady_clock::now();
    if (frames_ == 1 ||
        std::chrono::duration<double>(now - last_stats_).count() >= kStatsIntervalSeconds) {
      last_stats_ = now;
      controller_.set_frame_stats(static_cast<float>(std::round(smoothed_fps_)), scale);
    }
    const int limit = controller_.settings().frame_limit_fps;
    pacer_.set_limit(limit, limit != 0 && vsync_in_use_ ? refresh_hz() : 0.0);
    if (const std::uint64_t wait_ns = pacer_.sleep_ns(SDL_GetTicksNS()); wait_ns > 0U) {
      SDL_DelayNS(wait_ns);
    }
  }

  // --frames in window mode quits after that many frames (smoke tests on a real display).
  [[nodiscard]] bool frame_limit_reached() const {
    return options_.frames_given && frames_ >= options_.frames;
  }

private:
  // Any key, button, or wheel, or a real move of the pointer.
  bool quits_screensaver(const SDL_Event& event) {
    switch (event.type) {
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_WHEEL:
      return true;
    case SDL_EVENT_MOUSE_MOTION:
      return motion_.moved(event.motion.x, event.motion.y);
    // Motion is relative to the window: when it moves or grows into full screen, a still pointer
    // gets new coordinates.
    case SDL_EVENT_WINDOW_MOVED:
    case SDL_EVENT_WINDOW_RESIZED:
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
    case SDL_EVENT_WINDOW_ENTER_FULLSCREEN:
    case SDL_EVENT_WINDOW_DISPLAY_CHANGED:
      motion_.reset();
      return false;
    default:
      return false;
    }
  }

  // 0 when unknown.
  [[nodiscard]] double refresh_hz() const {
    const SDL_DisplayMode* mode = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(window_));
    return mode != nullptr ? static_cast<double>(mode->refresh_rate) : 0.0;
  }

  SDL_Window* window_;
  const DesktopCliOptions& options_;
  DesktopController& controller_;
  SettingsKeeper& keeper_;
  ApplyVsync apply_vsync_;
  std::optional<bool> vsync_wanted_; // As last applied; empty before the first frame.
  bool vsync_in_use_ = false;
  app::FramePacer pacer_;
  DemoAudioSource* demo_audio_ = nullptr;
  std::string live_audio_label_;
  bool dragging_slider_ = false;
  ScreensaverMotion motion_;
  std::chrono::steady_clock::time_point last_frame_ = std::chrono::steady_clock::now();
  double last_dt_ = 0.0;
  double smoothed_fps_ = 60.0;
  std::chrono::steady_clock::time_point last_stats_ = last_frame_;
  std::uint64_t frames_ = 0;
  bool cursor_visible_ = true;
  std::shared_ptr<PendingDialogs> pending_dialogs_;
};

std::uint64_t random_seed() {
  std::random_device device;
  return (static_cast<std::uint64_t>(device()) << 32U) ^ device();
}

int fail(std::string_view what) {
  report_fatal(std::string(what) + ": " + SDL_GetError());
  return 1;
}

SDL_WindowFlags window_flags(const DesktopCliOptions& options) {
  SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
  if (options.fullscreen) {
    flags |= SDL_WINDOW_FULLSCREEN;
  }
  return flags;
}

#if SPECTRAE_DESKTOP_HAS_GL
// Records a window run for --out. The readbacks wait for the GPU, so only a few frames pay for one.
class WindowTelemetry {
public:
  WindowTelemetry(const GlWindow& gl, const AudioSetup& audio) : meter_(*audio.source) {
    report_.renderer = gl.renderer();
    report_.gl_version = std::string(gl::current_version());
    report_.audio_source = audio.id;
    report_.audio_banner = audio.banner;
    if (const SDL_DisplayMode* mode =
            SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(gl.window()))) {
      report_.display_hz = mode->refresh_rate;
    }
  }

  ports::IAudioSource* audio() {
    return &meter_;
  }

  // After the visualization is drawn into `internal`, before the swap.
  void sample_video(std::uint32_t internal, const app::Dimensions& dims) {
    if (report_.frames_rendered % kSampleEvery != 0) {
      return;
    }
    GlCompositor::blit(internal, dims.width, dims.height, thumbnail_.target().framebuffer,
                       kThumbnailWidth, kThumbnailHeight);
    adapters::render_gl::ImageBuffer image = thumbnail_.read_pixels();
    report_.non_black_samples += image.is_all_black() ? 0U : 1U;
    if (report_.video_samples++ > 0) {
      report_.max_motion = std::max(report_.max_motion, mean_abs_diff(previous_, image));
    }
    previous_ = std::move(image);
  }

  // After the swap.
  void end_frame(const app::Director& director, double tick_ms, std::optional<double> gpu_ms,
                 bool overlay_visible) {
    const auto now = std::chrono::steady_clock::now();
    report_.add_frame(std::chrono::duration<double, std::milli>(now - last_swap_).count(), tick_ms,
                      gpu_ms);
    last_swap_ = now;
    report_.overlay_visible_frames += overlay_visible ? 1U : 0U;
    const double scale = director.latest_resolution().scale;
    report_.min_scale = std::min(report_.min_scale, scale);
    report_.final_scale = scale;
    // The spectrum only changes when the frame read audio.
    if (meter_.samples() > samples_seen_) {
      samples_seen_ = meter_.samples();
      const core::SpectrumSnapshot& spectrum = director.latest_spectrum();
      report_.max_spectrum_rms =
          std::max(report_.max_spectrum_rms, static_cast<double>(spectrum.rms));
      report_.beats += spectrum.beat_detected ? 1U : 0U;
    }
  }

  // Throws when the report cannot be written.
  void write(const std::filesystem::path& path, const Pipeline& pipeline, const WindowSize& size) {
    report_.engine = engine_kind_name(pipeline.shown_kind());
    report_.engine_switches = static_cast<std::uint32_t>(pipeline.engine_switches());
    report_.width = size.width;
    report_.height = size.height;
    report_.presets_loaded = pipeline.session->stats().presets_loaded;
    report_.audio_samples = meter_.samples();
    report_.audio_nonzero_samples = meter_.nonzero_samples();
    report_.audio_peak = meter_.peak();
    std::error_code ec;
    if (path.has_parent_path()) {
      std::filesystem::create_directories(path.parent_path(), ec);
    }
    std::ofstream file(path);
    file << window_json(report_);
    file.close();
    if (!file) {
      throw std::runtime_error("cannot write " + path.string());
    }
    std::cout << "report: " << path.string() << "\n";
  }

private:
  static constexpr std::uint64_t kSampleEvery = 30;
  static constexpr std::uint32_t kThumbnailWidth = 64;
  static constexpr std::uint32_t kThumbnailHeight = 36;

  WindowReport report_;
  MeteredAudioSource meter_;
  adapters::render_gl::OffscreenFramebuffer thumbnail_{kThumbnailWidth, kThumbnailHeight};
  adapters::render_gl::ImageBuffer previous_;
  std::uint64_t samples_seen_ = 0;
  std::chrono::steady_clock::time_point last_swap_ = std::chrono::steady_clock::now();
};

void log_warning(const std::string& text) {
  std::cerr << "spectrae_desktop: " << text << "\n";
}

// Throws GlUnavailable when the machine has no usable GL context.
int run_window_gl(const DesktopCliOptions& options, const UserDataPaths& data, EngineKind kind,
                  AudioSetup& audio, SettingsKeeper& keeper, std::string initial_status) {
  const GlWindow gl(static_cast<int>(effective_window_width(options)),
                    static_cast<int>(effective_window_height(options)), window_flags(options));
  SDL_Window* window = gl.window();

  int exit_code = 0;
  try {
    const std::uint64_t seed = random_seed();
#ifdef _WIN32
    adapters::media_windows::WindowsMediaControl media;
#endif
    DesktopController controller(options.fullscreen);
    controller.set_language(system_language());
    controller.set_settings(keeper.settings());
    controller.set_app_info(make_app_info());
    controller.set_audio_label(audio.label);
    controller.set_audio_banner(audio.banner);
#ifdef _WIN32
    controller.set_media_control(&media);
#endif
    if (!options.selftest && !options.frames_given && !options.screensaver) {
      controller.show_first_run_if_needed();
      controller.set_no_sound_enabled(true);
    }
    if (!initial_status.empty() && !options.screensaver) {
      controller.show_status_message(std::move(initial_status));
    }
    DemoAudioSource demo_audio(audio.source.get());
    // Reading the interval back also catches a driver that reports success and ignores the change.
    const ApplyVsync apply_vsync = [](bool on) {
      int interval = 0;
      const bool applied = SDL_GL_SetSwapInterval(on ? 1 : 0);
      return SDL_GL_GetSwapInterval(&interval) ? interval != 0 : applied == on;
    };
    WindowLoop loop(window, options, controller, keeper, apply_vsync, &demo_audio, audio.label);
    WindowSize size = window_size(window);
    adapters::render_gl::OffscreenFramebuffer internal(size.width, size.height);
    GpuFrameTimer gpu_timer;
    FrameCostTracker frame_cost;
    const std::filesystem::path& imported_dir = data.imported_dir;
    const std::vector<std::filesystem::path> texture_dirs = resolve_texture_dirs(options, data);
    const std::unique_ptr<BackgroundImages> thumbnails = make_thumbnails(options, data);
    GlOverlayRenderer overlay(thumbnails.get());
    ThumbnailCapturer thumbnail_capturer(imported_dir);
    std::optional<WindowTelemetry> telemetry;
    if (options.out_given) {
      telemetry.emplace(gl, audio);
    }
    ports::IAudioSource* const audio_source = telemetry ? telemetry->audio() : &demo_audio;
    SteadyClock clock;
    std::unique_ptr<Pipeline> pipeline;
    const auto director = [&pipeline]() -> app::Director& { return pipeline->session->director(); };
    const auto show_pipeline = [&](EngineKind shown) {
      controller.bind_director(nullptr);
      pipeline.reset();
      pipeline =
          make_pipeline(shown, options, data, clock, audio_source, seed, controller.settings());
      director().set_on_preset_broken([&controller](const core::PresetMetadata& preset) {
        const std::string& label = preset.name.empty() ? preset.id : preset.name;
        controller.show_status_message(
            ui::words::kCouldNotLoad.in(controller.state().language, {label}));
      });
      controller.bind_director(&director());
    };
    show_pipeline(kind);

    double frame_cost_ms = 0.0;
    bool running = true;
    while (running && !loop.frame_limit_reached()) {
      running = loop.pump();
      if (!running) {
        break;
      }
      const WindowSize next_size = loop.begin_frame();
      if (const std::vector<std::filesystem::path> imports = loop.take_pending_imports();
          !imports.empty() && !imported_dir.empty()) {
        const auto res = adapters::preset_manifest::import_preset_paths(
            imported_dir, imports, {}, director().catalog().presets());
        director().reload_presets();
        for (const std::string& fav_id : res.favorite_ids) {
          director().set_favorite(fav_id, true);
        }
        controller.show_status_message(import_message(res, controller.state().language));
      }
      if (const std::optional<std::filesystem::path> export_path = loop.take_pending_export()) {
        const auto res = adapters::preset_manifest::export_liked_to_file(
            director().catalog().presets(), texture_dirs, *export_path);
        if (!res.ok) {
          std::cerr << "spectrae_desktop: export failed: " << res.error << "\n";
        }
        controller.show_status_message(export_message(res, controller.state().language));
      }
      if (next_size.width != size.width || next_size.height != size.height) {
        size = next_size;
        internal.resize(size.width, size.height);
      }

      const ui::UiState& state = controller.state();
      overlay.set_frame({0, size.width, size.height}, controller.revision());
      if (controller.visual_covered()) {
        // The overlay is opaque: no engine frame, and nothing for the governor to learn from.
        pipeline->session->tick_covered();
        gpu_timer.discard_in_flight();
        frame_cost.reset();
        frame_cost_ms = 0.0;
        overlay.render_overlay(state, controller.viewport(), controller.input_mode());
        SDL_GL_SwapWindow(window);
        if (telemetry) {
          telemetry->end_frame(director(), 0.0, std::nullopt, true);
        }
        loop.end_frame(director().latest_resolution().scale);
        continue;
      }

      // No glFinish: GPU time comes from timer queries read frames later, CPU time from the tick.
      const std::optional<double> gpu_ms = gpu_timer.poll();
      frame_cost.add_gpu_sample(gpu_ms);
      gpu_timer.begin();
      const std::uint64_t switches_before = pipeline->engine_switches();
      const float scale_before = director().latest_resolution().scale;
      // NVIDIA's threaded Windows driver waits for vsync in the first call that synchronizes with
      // its worker thread, which used to be inside the tick. On an idle GPU the governor then saw a
      // whole refresh period as frame cost and sank to the lowest scale. Take the wait here.
      (void)glGetError();
      const auto tick_start = std::chrono::steady_clock::now();
      const ports::RenderTarget target{internal.target().framebuffer, size.width, size.height};
      bool engine_replaced = false;
      if (pipeline->kind != EngineKind::ProjectM) {
        pipeline->session->tick(target, frame_cost_ms);
      } else if (!tick_with_recovery(*pipeline->session, target, frame_cost_ms, &log_warning)) {
        log_warning("falling back to the native engine until the next start");
        show_pipeline(EngineKind::Native);
        pipeline->session->tick(target);
        engine_replaced = true;
      }
      const double tick_ms =
          std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tick_start)
              .count();
      const app::Dimensions dims = director().internal_dimensions(size.width, size.height);
      if (const auto captured =
              thumbnail_capturer.tick(director().current_preset(), loop.last_dt(),
                                      internal.target().framebuffer, dims.width, dims.height)) {
        director().set_preset_thumbnail(captured->preset_id, captured->thumbnail_rel_path);
        if (thumbnails) {
          thumbnails->invalidate(captured->thumbnail_rel_path);
        }
      }
      GlCompositor::blit(internal.target().framebuffer, dims.width, dims.height, 0, size.width,
                         size.height);
      // A screensaver shows the visual alone: whatever the controller has to say waits.
      if (state.has_content() && !options.screensaver) {
        overlay.render_overlay(state, controller.viewport(), controller.input_mode());
      }
      gpu_timer.end();
      if (controller.settings().frame_limit_fps != 0) {
        // The query's end must reach the GPU before the limiter sleeps, or the sleep counts as GPU
        // time. Presenting usually flushes, but not on every driver.
        glFlush();
      }
      frame_cost_ms = frame_cost.cost_ms(tick_ms);
      const float scale = director().latest_resolution().scale;
      if (engine_replaced || scale != scale_before ||
          pipeline->engine_switches() != switches_before) {
        // Frames still in flight ran at the old scale or on the other engine: fed to the new
        // scale's governor window, heavy ones would trigger a second, cascading step-down.
        gpu_timer.discard_in_flight();
        frame_cost.reset();
        frame_cost_ms = 0.0;
      }
      if (telemetry) {
        telemetry->sample_video(internal.target().framebuffer, dims);
      }
      SDL_GL_SwapWindow(window);
      if (telemetry) {
        telemetry->end_frame(director(), tick_ms, gpu_ms, state.overlay_visible());
      }
      loop.end_frame(scale);
    }
    if (telemetry) {
      telemetry->write(options.out, *pipeline, size);
    }
    controller.bind_director(nullptr);
  } catch (const std::exception& e) {
    report_fatal(e.what(), window);
    exit_code = 1;
  }
  return exit_code;
}
#endif

// No GL engine: the overlay over a frozen test pattern through SDL_Renderer.
int run_window_software(const DesktopCliOptions& options, const UserDataPaths& data,
                        AudioSetup& audio, SettingsKeeper& keeper, std::string initial_status) {
  const int width = static_cast<int>(effective_window_width(options));
  const int height = static_cast<int>(effective_window_height(options));
  SDL_Window* window = nullptr;
  SDL_Renderer* renderer = nullptr;
  if (!SDL_CreateWindowAndRenderer("Spectrae", width, height, window_flags(options), &window,
                                   &renderer)) {
    return fail("SDL_CreateWindowAndRenderer");
  }

  int exit_code = 0;
  SDL_Texture* background = nullptr;
  SDL_Texture* overlay_texture = nullptr;
  const auto replace_texture = [renderer](SDL_Texture*& texture, const ui::RgbaImage& image,
                                          SDL_BlendMode blend) {
    const auto w = static_cast<int>(image.width);
    const auto h = static_cast<int>(image.height);
    if (texture == nullptr || texture->w != w || texture->h != h) {
      SDL_DestroyTexture(texture);
      texture =
          SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING, w, h);
      if (texture == nullptr) {
        throw std::runtime_error(std::string("SDL_CreateTexture: ") + SDL_GetError());
      }
      SDL_SetTextureBlendMode(texture, blend);
    }
    SDL_UpdateTexture(texture, nullptr, image.rgba.data(), w * 4);
  };
  try {
    SteadyClock clock;
#ifdef _WIN32
    adapters::media_windows::WindowsMediaControl media;
#endif
    DesktopController controller(options.fullscreen);
    controller.set_language(system_language());
    controller.set_settings(keeper.settings());
    controller.set_app_info(make_app_info());
    controller.set_audio_label(audio.label);
    controller.set_audio_banner(audio.banner);
#ifdef _WIN32
    controller.set_media_control(&media);
#endif
    if (!options.selftest && !options.frames_given && !options.screensaver) {
      controller.show_first_run_if_needed();
      controller.set_no_sound_enabled(true);
    }
    if (!initial_status.empty() && !options.screensaver) {
      controller.show_status_message(std::move(initial_status));
    }
    DemoAudioSource demo_audio(audio.source.get());
    const ApplyVsync apply_vsync = [renderer](bool on) {
      int vsync = SDL_RENDERER_VSYNC_DISABLED;
      const bool applied = SDL_SetRenderVSync(renderer, on ? 1 : SDL_RENDERER_VSYNC_DISABLED);
      return SDL_GetRenderVSync(renderer, &vsync) ? vsync != SDL_RENDERER_VSYNC_DISABLED
                                                  : applied == on;
    };
    WindowLoop loop(window, options, controller, keeper, apply_vsync, &demo_audio, audio.label);
    std::unique_ptr<Pipeline> pipeline = make_pipeline(
        EngineKind::None, options, data, clock, &demo_audio, random_seed(), controller.settings());
    controller.bind_director(&pipeline->session->director());

    WindowSize size{};
    OverlayLayer overlay;
    bool running = true;
    while (running && !loop.frame_limit_reached()) {
      running = loop.pump();
      if (!running) {
        break;
      }
      const WindowSize next_size = loop.begin_frame();
      if (next_size.width != size.width || next_size.height != size.height) {
        size = next_size;
        replace_texture(background, ui::make_test_pattern(size.width, size.height),
                        SDL_BLENDMODE_NONE);
      }
      if (controller.visual_covered()) {
        pipeline->session->tick_covered();
      } else {
        pipeline->session->tick({0, size.width, size.height});
      }
      SDL_RenderClear(renderer);
      if (!options.screensaver) { // A still pattern for hours would burn into some screens.
        SDL_RenderTexture(renderer, background, nullptr, nullptr);
      }
      if (controller.state().has_content() && !options.screensaver) {
        if (overlay.refresh(controller.state(), controller.viewport(), controller.revision(),
                            controller.input_mode())) {
          replace_texture(overlay_texture, overlay.image(), SDL_BLENDMODE_BLEND_PREMULTIPLIED);
        }
        SDL_RenderTexture(renderer, overlay_texture, nullptr, nullptr);
      }
      SDL_RenderPresent(renderer);
      loop.end_frame(1.0F);
    }
  } catch (const std::exception& e) {
    report_fatal(e.what(), window);
    exit_code = 1;
  }
  SDL_DestroyTexture(overlay_texture);
  SDL_DestroyTexture(background);
  SDL_DestroyRenderer(renderer);
  SDL_DestroyWindow(window);
  return exit_code;
}

std::string run_cli_imports(const DesktopCliOptions& options, const UserDataPaths& data) {
  if (options.import_paths.empty()) {
    return {};
  }
  const std::filesystem::path& imported_dir = data.imported_dir;
  if (imported_dir.empty()) {
    std::cerr << "spectrae_desktop: no import directory available\n";
    return {};
  }
  const auto result =
      adapters::preset_manifest::import_preset_paths(imported_dir, options.import_paths);
  std::cout << "spectrae_desktop: " << import_message(result, ui::Language::English) << "\n";
  return import_message(result, system_language());
}

} // namespace

int run_window(const DesktopCliOptions& options) {
  const UserDataPaths data = resolve_user_data(options);
  std::string initial_status = run_cli_imports(options, data);
  AudioSetup audio = make_audio(options);
  if (!audio.error.empty()) {
    report_fatal(audio.error);
    return 2;
  }
  SettingsKeeper keeper(make_settings_store(data));
  std::string engine_error;
  const std::optional<EngineKind> kind = resolve_engine(options.engine, engine_error);
  if (!kind) {
    report_fatal(engine_error);
    return 2;
  }
  SdlSession sdl(options.screensaver);
  if (!sdl.ok) {
    return fail("SDL_Init(VIDEO)");
  }
  const auto finish = [&keeper](int exit_code) {
    if (!keeper.flush()) {
      std::cerr << "spectrae_desktop: could not save the settings\n";
    }
    return exit_code;
  };
#if SPECTRAE_DESKTOP_HAS_GL
  if (*kind != EngineKind::None) {
    try {
      return finish(run_window_gl(options, data, *kind, audio, keeper, initial_status));
    } catch (const GlUnavailable& e) {
      if (options.engine != EngineChoice::Auto) {
        report_fatal(e.what());
        return 1;
      }
      std::cerr << "spectrae_desktop: " << e.what() << "\n";
      std::cerr << "spectrae_desktop: showing the overlay without an engine\n";
      initial_status = ui::words::kNoOpenGl.in(system_language());
    }
  }
#endif
  return finish(run_window_software(options, data, audio, keeper, initial_status));
}

} // namespace spectrae::hosts::desktop

int main(int argc, char** argv) {
  using namespace spectrae::hosts::desktop;
  std::vector<std::string_view> args;
  for (int i = 1; i < argc; ++i) {
    args.emplace_back(argv[i]);
  }
  attach_parent_console(args);
  const CliParseResult parsed = parse_cli(args);
  if (!parsed.options) {
    report_fatal(parsed.error);
    std::cerr << usage_text();
    return 2;
  }
  if (parsed.options->show_help) {
    std::cout << usage_text();
    return 0;
  }
  if (parsed.options->screensaver_preview) {
    return 0; // Screen Saver Settings shows its own picture in the preview.
  }
  if (parsed.options->selftest) {
    return run_selftest(*parsed.options);
  }
  try {
    return run_window(*parsed.options);
  } catch (const std::exception& e) {
    report_fatal(e.what());
    return 1;
  }
}
