// Spectrae Android host: the composition root SpectraeActivity (an SDLActivity) runs on its native
// thread through the SDL3 main callbacks. It owns the GLES 3.0 window and wires ProjectMEngine
// (with a bundled curated .milk pack extracted into cache) plus instant fallback/toggle to
// NativeShaderEngine, the audio that AudioCapture.kt pushes over JNI, and the touch overlay.
// Kotlin only handles permissions, capture, the JNI bridge, and the thin
// screen reader bridge.

#define SDL_MAIN_USE_CALLBACKS 1

#include "adapters/audio_android/android_audio_source.hpp"
#include "adapters/engine_native/native_shader_engine.hpp"
#include "adapters/media_android/android_media_control.hpp"
#include "adapters/preset_manifest/combined_preset_repository.hpp"
#include "adapters/preset_manifest/preset_import_export.hpp"
#include "adapters/preset_manifest/preset_manifest_repository.hpp"
#include "adapters/render_gl/offscreen_framebuffer.hpp"
#include "adapters/settings_json/settings_json_store.hpp"
#include "app/frame_pacer.hpp"
#include "app/session.hpp"
#include "hosts/android/accessibility.hpp"
#include "hosts/android/pack_extractor.hpp"
#include "hosts/android/touch_input.hpp"
#include "hosts/android/tv_input.hpp"
#include "hosts/desktop/app_info.hpp"
#include "hosts/desktop/background_images.hpp"
#include "hosts/desktop/desktop_controller.hpp"
#include "hosts/desktop/engine_switch.hpp"
#include "hosts/desktop/gl_compositor.hpp"
#include "hosts/desktop/gl_overlay_renderer.hpp"
#include "hosts/desktop/host_support.hpp"
#include "hosts/desktop/preferences_keeper.hpp"
#include "hosts/desktop/settings_keeper.hpp"
#include "hosts/desktop/system_language.hpp"
#include "hosts/desktop/thumbnail_capturer.hpp"
#include "hosts/desktop/visual_recovery.hpp"
#include "hosts/desktop/visual_transfers.hpp"
#include "ports/i_audio_source.hpp"
#include "ports/i_preset_repository.hpp"
#include "ports/i_visualizer_engine.hpp"
#include "selftest_driver.hpp"

#if SPECTRAE_ANDROID_HAS_PROJECTM
#include "adapters/engine_projectm/projectm_engine.hpp"
#endif

#include <GLES3/gl3.h>
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <fcntl.h>
#include <jni.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using spectrae::adapters::audio_android::AndroidAudioSource;
using spectrae::adapters::audio_android::AndroidCaptureMode;
using spectrae::adapters::preset_manifest::ImportFile;
using spectrae::adapters::preset_manifest::OwnedFd;
namespace desktop = spectrae::hosts::desktop;
namespace android = spectrae::hosts::android;

constexpr std::uint32_t kSampleRate = 48000; // AudioCapture.kt creates its source with these.
constexpr std::uint32_t kChannels = 2;
// FPS and scale readout cadence; each update that changes the text lays the overlay out again.
constexpr double kOverlayStatsSeconds = 1.0;
constexpr double kLogStatsSeconds = 5.0;
// Longer frame gaps (the app was paused) do not advance the overlay timer or the FPS estimate.
constexpr double kMaxFrameSeconds = 0.25;
constexpr double kMaxInstantFps = 1000.0;
// A fixed preset order, so every selftest run renders the same thing.
constexpr std::uint64_t kSelftestSeed = 39;
constexpr std::string_view kBundledPackAssetPrefix = "presets";

// What a pipeline is built on.
enum class EngineKind : std::uint8_t {
  ProjectM, // With Spectrum bars next to the MilkDrop presets.
  Native,   // The fallback when projectM cannot start: only the app's own visuals.
};

const char* engine_log_name(EngineKind kind) {
  return kind == EngineKind::ProjectM ? "ProjectMEngine" : "NativeShaderEngine";
}

const char* engine_report_name(EngineKind kind) {
  return kind == EngineKind::ProjectM ? "projectm" : "native";
}

// Published by SpectraeActivity once AudioCapture.kt has created it. The activity clears and
// destroys it only after this native thread has ended, so a loaded pointer stays valid.
std::atomic<AndroidAudioSource*> g_audio{nullptr};
// Permission updates from SpectraeActivity (UI thread), consumed on the render thread.
std::atomic<bool> g_audio_permission_granted{true};
std::atomic<std::uint64_t> g_audio_permission_seq{0};
// Screen reader nodes and actions, shared with ScreenReaderBridge.kt on the UI thread. Idle while
// no screen reader is on.
android::AccessibilityBridge g_accessibility;

// What the user chose in the system's pickers, on its way from SpectraeActivity to the render
// thread.
struct PendingTransfers {
  std::vector<ImportFile> imports;
  OwnedFd export_fd;
  std::string export_document; // The URI behind `export_fd`.
};

// Closed once the app quits, so nothing chosen later waits in here for the next run.
std::mutex g_transfer_mutex;
bool g_transfers_open = true;
PendingTransfers g_pending_transfers;

PendingTransfers take_pending_transfers() {
  const std::lock_guard lock(g_transfer_mutex);
  return std::exchange(g_pending_transfers, {});
}

PendingTransfers close_pending_transfers() {
  const std::lock_guard lock(g_transfer_mutex);
  g_transfers_open = false;
  return std::exchange(g_pending_transfers, {});
}

// The activity keeps its descriptor and closes it, whatever happens here.
OwnedFd duplicate(jint fd) {
  return OwnedFd(::fcntl(static_cast<int>(fd), F_DUPFD_CLOEXEC, 0));
}

// The system's font size and animation settings, which the UI follows.
struct DisplaySettings {
  float text_scale = 1.0F;
  bool reduced_motion = false;
};

// Clears and reports a pending Java exception. No other JNI work may follow one, so every lookup
// and call that can throw is checked.
bool threw(JNIEnv* env) {
  if (!env->ExceptionCheck()) {
    return false;
  }
  env->ExceptionClear();
  return true;
}

// `result`, or nothing when producing it threw.
template <typename T> T unless_threw(JNIEnv* env, T result) {
  return threw(env) ? T{} : result;
}

// The text of a Java string, whose local reference this frees. Nothing for null or a failure.
std::optional<std::string> take_string(JNIEnv* env, jstring string) {
  struct Chars {
    JNIEnv* env;
    jstring string;
    const char* utf = nullptr;
    ~Chars() {
      if (utf != nullptr) {
        env->ReleaseStringUTFChars(string, utf);
      }
      env->DeleteLocalRef(string);
    }
  };
  Chars chars{env, string};
  if (string != nullptr) {
    chars.utf = unless_threw(env, env->GetStringUTFChars(string, nullptr));
  }
  return chars.utf != nullptr ? std::optional<std::string>(chars.utf) : std::nullopt;
}

// Runs `use(env, activity)` in a local frame of its own, if the activity can be reached.
template <typename Use> void with_activity(Use use) {
  auto* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
  auto activity = static_cast<jobject>(SDL_GetAndroidActivity());
  if (env == nullptr || activity == nullptr) {
    return;
  }
  if (env->PushLocalFrame(16) == 0) {
    use(env, activity);
    env->PopLocalFrame(nullptr);
  } else {
    env->ExceptionClear(); // An OutOfMemoryError.
  }
  env->DeleteLocalRef(activity);
}

// The object `object.name()` returns; null for a null object or a failure.
jobject call(JNIEnv* env, jobject object, const char* name, const char* signature) {
  if (object == nullptr) {
    return nullptr;
  }
  jmethodID method =
      unless_threw(env, env->GetMethodID(env->GetObjectClass(object), name, signature));
  return method != nullptr ? unless_threw(env, env->CallObjectMethod(object, method)) : nullptr;
}

// Calls a zero-argument void method on SpectraeActivity.
void call_activity_void(const char* name) {
  with_activity([name](JNIEnv* env, jobject activity) {
    jmethodID method =
        unless_threw(env, env->GetMethodID(env->GetObjectClass(activity), name, "()V"));
    if (method != nullptr) {
      env->CallVoidMethod(activity, method);
      (void)threw(env);
    }
  });
}

// Calls a zero-argument boolean method on SpectraeActivity; false when the call fails.
bool call_activity_bool(const char* name) {
  bool result = false;
  with_activity([name, &result](JNIEnv* env, jobject activity) {
    jmethodID method =
        unless_threw(env, env->GetMethodID(env->GetObjectClass(activity), name, "()Z"));
    if (method != nullptr) {
      const jboolean value = env->CallBooleanMethod(activity, method);
      result = !threw(env) && value == JNI_TRUE;
    }
  });
  return result;
}

// Deletes the empty document of an export that will not be written.
void discard_export(const std::string& document) {
  with_activity([&document](JNIEnv* env, jobject activity) {
    jmethodID method =
        unless_threw(env, env->GetMethodID(env->GetObjectClass(activity), "discardExport",
                                           "(Ljava/lang/String;)V"));
    jstring uri =
        method != nullptr ? unless_threw(env, env->NewStringUTF(document.c_str())) : nullptr;
    if (uri != nullptr) {
      env->CallVoidMethod(activity, method, uri);
      (void)threw(env);
    }
  });
}

// Tells ScreenReaderBridge.kt that the nodes changed or a message should be read out.
void notify_accessibility(const std::string& announcement) {
  with_activity([&announcement](JNIEnv* env, jobject activity) {
    jmethodID method =
        unless_threw(env, env->GetMethodID(env->GetObjectClass(activity), "onAccessibilityUpdate",
                                           "(Ljava/lang/String;)V"));
    if (method == nullptr) {
      return;
    }
    jstring text = announcement.empty() ? nullptr : env->NewStringUTF(announcement.c_str());
    if (threw(env)) {
      return;
    }
    env->CallVoidMethod(activity, method, text);
    (void)threw(env);
  });
}

// Android's TV UI mode (SDL_IsTV), or else the system feature of leanback or of Fire TV, which
// Amazon documents for telling its devices apart.
bool detect_television() {
  bool found = SDL_IsTV();
  with_activity([&found](JNIEnv* env, jobject activity) {
    jobject packages =
        call(env, activity, "getPackageManager", "()Landroid/content/pm/PackageManager;");
    if (packages == nullptr) {
      return;
    }
    jmethodID has =
        unless_threw(env, env->GetMethodID(env->GetObjectClass(packages), "hasSystemFeature",
                                           "(Ljava/lang/String;)Z"));
    if (has == nullptr) {
      return;
    }
    for (const char* feature : {"android.software.leanback", "amazon.hardware.fire_tv"}) {
      jstring name = unless_threw(env, env->NewStringUTF(feature));
      if (name == nullptr) {
        return;
      }
      const jboolean present = env->CallBooleanMethod(packages, has, name);
      found = found || (!threw(env) && present == JNI_TRUE);
    }
  });
  return found;
}

// The system's font size and animation settings, which the UI follows. Both are changed outside the
// app, so they are read at start, on return, and when the window gets the focus back.
DisplaySettings read_display_settings() {
  DisplaySettings settings;
  with_activity([&settings](JNIEnv* env, jobject activity) {
    // Larger system text would no longer fit the controls (docs/ui/spec.md).
    constexpr float kMaxTextScale = 1.3F;
    jobject resources = call(env, activity, "getResources", "()Landroid/content/res/Resources;");
    jobject config =
        call(env, resources, "getConfiguration", "()Landroid/content/res/Configuration;");
    if (config != nullptr) {
      jfieldID field =
          unless_threw(env, env->GetFieldID(env->GetObjectClass(config), "fontScale", "F"));
      if (field != nullptr) {
        settings.text_scale = std::min(env->GetFloatField(config, field), kMaxTextScale);
      }
    }
    jobject resolver =
        call(env, activity, "getContentResolver", "()Landroid/content/ContentResolver;");
    jclass global = unless_threw(env, env->FindClass("android/provider/Settings$Global"));
    if (resolver == nullptr || global == nullptr) {
      return;
    }
    jmethodID get_float = unless_threw(
        env, env->GetStaticMethodID(global, "getFloat",
                                    "(Landroid/content/ContentResolver;Ljava/lang/String;F)F"));
    if (get_float == nullptr) {
      return;
    }
    jstring name = unless_threw(env, env->NewStringUTF("animator_duration_scale"));
    if (name == nullptr) {
      return;
    }
    const float scale = env->CallStaticFloatMethod(global, get_float, resolver, name, 1.0F);
    // "Remove animations" sets the scale to zero.
    settings.reduced_motion = !threw(env) && scale == 0.0F;
  });
  return settings;
}

// The system bars and display cutout the window has to keep clear of, in pixels. Nothing below
// Android 11, or while the window has no insets yet.
std::optional<android::EdgeInsets> read_bars_and_cutout() {
  std::optional<android::EdgeInsets> found;
  if (SDL_GetAndroidSDKVersion() < 30) {
    return found;
  }
  with_activity([&found](JNIEnv* env, jobject activity) {
    jobject window = call(env, activity, "getWindow", "()Landroid/view/Window;");
    jobject view = call(env, window, "getDecorView", "()Landroid/view/View;");
    jobject insets = call(env, view, "getRootWindowInsets", "()Landroid/view/WindowInsets;");
    if (insets == nullptr) {
      return;
    }
    jclass type = unless_threw(env, env->FindClass("android/view/WindowInsets$Type"));
    if (type == nullptr) {
      return;
    }
    int mask = 0;
    for (const char* name : {"systemBars", "displayCutout"}) {
      jmethodID method = unless_threw(env, env->GetStaticMethodID(type, name, "()I"));
      if (method == nullptr) {
        return;
      }
      const jint bits = env->CallStaticIntMethod(type, method);
      if (threw(env)) {
        return;
      }
      mask |= bits;
    }
    jmethodID get = unless_threw(env, env->GetMethodID(env->GetObjectClass(insets), "getInsets",
                                                       "(I)Landroid/graphics/Insets;"));
    if (get == nullptr) {
      return;
    }
    jobject sides = unless_threw(env, env->CallObjectMethod(insets, get, mask));
    if (sides == nullptr) {
      return;
    }
    jclass sides_class = env->GetObjectClass(sides);
    jfieldID left = unless_threw(env, env->GetFieldID(sides_class, "left", "I"));
    jfieldID right =
        left != nullptr ? unless_threw(env, env->GetFieldID(sides_class, "right", "I")) : nullptr;
    if (right == nullptr) {
      return;
    }
    found = android::EdgeInsets{.left = static_cast<float>(env->GetIntField(sides, left)),
                                .right = static_cast<float>(env->GetIntField(sides, right))};
  });
  return found;
}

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

// One engine stack. Members are declared so the session goes first, then the engine, then the
// presets.
struct EnginePipeline {
  desktop::SteadyClock clock;
  std::unique_ptr<spectrae::ports::IPresetRepository> repository;
  std::unique_ptr<spectrae::ports::IVisualizerEngine> engine;
  std::unique_ptr<spectrae::app::Session> session;
  desktop::EngineSwitch* engine_switch = nullptr; // `engine` with projectM, else null.

  // The engine drawing now.
  [[nodiscard]] EngineKind shown_engine() const {
    return engine_switch != nullptr && !engine_switch->native_shown() ? EngineKind::ProjectM
                                                                      : EngineKind::Native;
  }
  [[nodiscard]] std::uint64_t engine_switches() const {
    return engine_switch != nullptr ? engine_switch->switches() : 0U;
  }
};

struct App {
  SDL_Window* window = nullptr;
  bool television = false; // The TV layout and the remote instead of touch.
  DisplaySettings display;
  // What read_bars_and_cutout() said, read again only when `insets_stale`.
  std::optional<android::EdgeInsets> bars_and_cutout;
  bool insets_stale = true;
  SDL_GLContext gl = nullptr;

  SharedAudioSource audio;
  desktop::DemoAudioSource demo_audio{&audio};
  std::uint64_t seen_permission_seq = 0;
  AndroidCaptureMode seen_capture_mode = AndroidCaptureMode::None;
  std::optional<spectrae::adapters::media_android::AndroidMediaControl> media;
  desktop::DesktopController controller{true};
  android::TouchTracker touch;

  android::PackExtractResult pack;
  std::unique_ptr<desktop::BackgroundImages> thumbnails; // Null without a pack.
  std::filesystem::path preferences_path;
  std::filesystem::path imported_dir;
  std::unique_ptr<desktop::PreferencesKeeper> preferences; // Outlives every engine stack.
  std::unique_ptr<desktop::VisualTransfers> transfers;     // Created by start_transfers().
  std::unique_ptr<desktop::SettingsKeeper> keeper; // Created by load_settings(), before any engine.
  bool has_active_engine = false;
  EngineKind active_engine = EngineKind::Native;
  std::uint64_t prior_engine_switches = 0; // Of the stacks freed so far, like the next one.
  std::uint64_t prior_presets_loaded = 0;

  desktop::EngineWork engine_work; // Of every engine stack, for the selftest.
  android::FrameWork frame_work;   // Of the frame being rendered, for the selftest.

  // GL objects: built and destroyed with the context current. Only one engine stack exists at a
  // time, except while a failed projectM one is replaced.
  std::unique_ptr<desktop::GlOverlayRenderer> overlay;
  std::unique_ptr<desktop::GpuFrameTimer> gpu_timer;
  std::unique_ptr<desktop::ThumbnailCapturer> thumbnail_capturer;
  std::unique_ptr<spectrae::adapters::render_gl::OffscreenFramebuffer> internal;
  std::unique_ptr<EnginePipeline> projectm;
  std::unique_ptr<EnginePipeline> native;
  std::unique_ptr<android::SelftestDriver> selftest; // Null outside `./x hw phone` runs.

  std::uint32_t width = 0;
  std::uint32_t height = 0;
  float density = 1.0F;
  bool paused = false;
  bool context_lost = false;

  // Governor input for the next tick: never measured with glFinish, which would stall the GPU.
  desktop::FrameCostTracker frame_cost;
  double frame_cost_ms = 0.0;
  std::uint64_t last_frame_ns = 0;
  std::uint64_t last_present_ns = 0; // When the last swap returned.
  double smoothed_fps = 60.0;
  spectrae::app::FramePacer pacer; // For the frame limit; a selftest runs without one.
  double overlay_stats_age = kOverlayStatsSeconds;
  double log_age = 0.0;
  std::uint64_t frames = 0;

  // Frames measured so far no longer describe the GPU work ahead (new engine or render scale, or a
  // resume from the background): drop them so the governor never sees them.
  void discard_frame_cost() {
    if (gpu_timer) {
      gpu_timer->discard_in_flight();
    }
    frame_cost.reset();
    frame_cost_ms = 0.0;
  }

  [[nodiscard]] EnginePipeline& active() {
    return *(active_engine == EngineKind::ProjectM ? projectm : native);
  }
  [[nodiscard]] spectrae::app::Session& session() {
    return *active().session;
  }

  [[nodiscard]] std::uint64_t presets_loaded() const {
    std::uint64_t total = prior_presets_loaded;
    for (const EnginePipeline* pipeline : {projectm.get(), native.get()}) {
      if (pipeline != nullptr) {
        total += pipeline->session->stats().presets_loaded;
      }
    }
    return total;
  }

  [[nodiscard]] std::uint64_t engine_switches() const {
    return prior_engine_switches + (projectm ? projectm->engine_switches() : 0U);
  }

  // Frees one engine stack; the caller activates (and binds) another before the next frame.
  void drop_pipeline(std::unique_ptr<EnginePipeline>& pipeline) {
    if (!pipeline) {
      return;
    }
    controller.bind_director(nullptr);
    prior_presets_loaded += pipeline->session->stats().presets_loaded;
    prior_engine_switches += pipeline->engine_switches();
    pipeline.reset();
  }

  void release_gl() {
    if (selftest) {
      selftest->release_gl();
    }
    drop_pipeline(projectm);
    drop_pipeline(native);
    has_active_engine = false;
    thumbnail_capturer.reset();
    gpu_timer.reset();
    internal.reset();
    overlay.reset();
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

std::optional<std::string> read_apk_asset(std::string_view asset_path) {
  const std::string path(asset_path);
  std::size_t size = 0;
  void* data = SDL_LoadFile(path.c_str(), &size);
  if (data == nullptr) {
    return std::nullopt;
  }
  std::string out(static_cast<const char*>(data), size);
  SDL_free(data);
  return out;
}

void prepare_preset_pack(App& app) {
  const char* cache_path = SDL_GetAndroidCachePath();
  const char* internal_path = SDL_GetAndroidInternalStoragePath();
  if (internal_path != nullptr && *internal_path != '\0') {
    app.preferences_path = std::filesystem::path(internal_path) / "preferences.json";
    app.imported_dir = std::filesystem::path(internal_path) / "imported";
  } else if (cache_path != nullptr && *cache_path != '\0') {
    app.preferences_path = std::filesystem::path(cache_path) / "preferences.json";
    app.imported_dir = std::filesystem::path(cache_path) / "imported";
  }

  if (cache_path == nullptr || *cache_path == '\0') {
    SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                "spectrae: SDL_GetAndroidCachePath unavailable; skipping curated pack");
    return;
  }
  app.pack = android::extract_preset_pack(std::filesystem::path(cache_path),
                                          kBundledPackAssetPrefix, &read_apk_asset);
  if (app.pack.ok) {
    std::vector<std::filesystem::path> thumb_dirs;
    if (!app.imported_dir.empty()) {
      thumb_dirs.push_back(app.imported_dir);
    }
    thumb_dirs.push_back(app.pack.pack_dir);
    app.thumbnails =
        std::make_unique<desktop::BackgroundImages>(desktop::image_files_in(std::move(thumb_dirs)));
    SDL_Log("spectrae: preset pack %s (%s, %zu files) at %s", app.pack.version.c_str(),
            app.pack.extracted ? "extracted" : "cached", app.pack.files_written,
            app.pack.pack_dir.c_str());
  } else {
    SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "spectrae: preset pack unavailable: %s",
                app.pack.error.c_str());
  }
}

void start_transfers(App& app) {
  // Selftest runs never read or write preferences.json.
  app.preferences = std::make_unique<desktop::PreferencesKeeper>(
      app.selftest ? std::filesystem::path{} : app.preferences_path);
  std::vector<std::filesystem::path> texture_dirs;
  if (!app.pack.textures_dir.empty()) {
    texture_dirs.push_back(app.pack.textures_dir);
  }
  if (!app.imported_dir.empty()) {
    texture_dirs.push_back(app.imported_dir / "textures");
  }
  app.transfers = std::make_unique<desktop::VisualTransfers>(app.imported_dir, *app.preferences,
                                                             std::move(texture_dirs));
}

// settings.json next to preferences.json. Selftest runs never read or write it.
void load_settings(App& app) {
  std::unique_ptr<spectrae::ports::ISettingsStore> store;
  if (!app.selftest && !app.preferences_path.empty()) {
    store = std::make_unique<spectrae::adapters::settings_json::SettingsJsonStore>(
        app.preferences_path.parent_path() / "settings.json");
  }
  app.keeper = std::make_unique<desktop::SettingsKeeper>(std::move(store));
  app.controller.set_settings(app.keeper->settings());
}

// Before the app goes to the background or ends: Android may kill it without another callback.
void flush_settings(App& app) {
  if (!app.preferences->flush()) {
    SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "spectrae: could not save preferences.json");
  }
  // A choice made since the last frame has not reached the keeper yet.
  app.keeper->update(app.controller.settings());
  if (!app.keeper->flush()) {
    SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "spectrae: could not save settings.json");
  }
}

spectrae::app::DirectorConfig director_config(const App& app, std::uint64_t seed) {
  spectrae::app::DirectorConfig config;
  config.seed = seed;
  config.last_resort_id = desktop::kSpectrumBarsId;
  // Dense screens (the SM-F966B main display is 4.3 MP) start below full scale, so the first
  // frames do not miss vsync before the governor steps down.
  config.governor.initial_scale = spectrae::app::initial_scale_for_output(app.width, app.height);
  return config;
}

// Shows an engine stack that is already built.
void show_pipeline(App& app, EngineKind kind) {
  app.active_engine = kind;
  app.controller.bind_director(&app.session().director());
  // GPU results still in flight measured the other engine.
  app.discard_frame_cost();
}

bool start_native_pipeline(App& app) {
  if (!app.native) {
    auto pipeline = std::make_unique<EnginePipeline>();
    // The likes and hidden visuals of the same file, so a run without projectM keeps them.
    pipeline->repository = app.preferences->wrap(
        std::make_unique<spectrae::adapters::preset_manifest::CombinedPresetRepository>(
            nullptr, std::filesystem::path{},
            app.selftest ? std::filesystem::path{} : app.preferences_path,
            desktop::native_builtin_presets()));
    pipeline->engine = std::make_unique<desktop::MeteredEngine>(
        std::make_unique<spectrae::adapters::engine_native::NativeShaderEngine>(), app.engine_work);
    pipeline->session = std::make_unique<spectrae::app::Session>(
        pipeline->clock, &app.demo_audio, pipeline->engine.get(), pipeline->repository.get(),
        nullptr, nullptr, director_config(app, app.selftest ? kSelftestSeed : random_seed()));
    desktop::apply_settings(pipeline->session->director(), app.controller.settings());
    if (!pipeline->session->start()) {
      return false;
    }
    if (app.controller.state().screen != spectrae::ui::UiScreen::FirstRun &&
        !pipeline->session->director().next_preset() &&
        pipeline->session->director().current_preset() == nullptr) {
      return false;
    }
    app.native = std::move(pipeline);
  }
  show_pipeline(app, EngineKind::Native);
  SDL_Log("spectrae: active engine NativeShaderEngine");
  return true;
}

// Builds the projectM stack unless it is there already, without showing it.
bool build_projectm_pipeline(App& app) {
#if SPECTRAE_ANDROID_HAS_PROJECTM
  if (app.projectm) {
    return true;
  }
  if (!app.pack.ok) {
    SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                "spectrae: ProjectMEngine unavailable (no extracted pack)");
    return false;
  }
  try {
    auto pipeline = std::make_unique<EnginePipeline>();
    const std::uint64_t seed = app.selftest ? kSelftestSeed : random_seed();
    // Selftest runs never read or mutate the user's preferences.json.
    const std::filesystem::path prefs =
        app.selftest ? std::filesystem::path{} : app.preferences_path;
    auto manifest_repo =
        std::make_unique<spectrae::adapters::preset_manifest::PresetManifestRepository>(
            app.pack.manifest_path, prefs);
    std::unique_ptr<spectrae::ports::IPresetRepository> bundled =
        std::make_unique<desktop::PathResolvingRepository>(std::move(manifest_repo),
                                                           app.pack.pack_dir);
    pipeline->repository = app.preferences->wrap(
        std::make_unique<spectrae::adapters::preset_manifest::CombinedPresetRepository>(
            std::move(bundled), app.selftest ? std::filesystem::path{} : app.imported_dir, prefs,
            std::vector{desktop::spectrum_bars_preset()}));

    spectrae::adapters::engine_projectm::ProjectMConfig pm_config;
    pm_config.rng_seed = static_cast<std::uint32_t>(seed);
    if (!app.pack.textures_dir.empty()) {
      pm_config.texture_search_paths.push_back(app.pack.textures_dir.string());
    }
    if (!app.selftest && !app.imported_dir.empty()) {
      pm_config.texture_search_paths.push_back((app.imported_dir / "textures").string());
    }
    pm_config.on_preset_error = [](std::string_view preset, std::string_view reason) {
      SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "spectrae: projectM preset failed (%.*s): %.*s",
                  static_cast<int>(preset.size()), preset.data(), static_cast<int>(reason.size()),
                  reason.data());
    };
    auto engine = std::make_unique<desktop::EngineSwitch>(
        std::make_unique<spectrae::adapters::engine_projectm::ProjectMEngine>(pm_config),
        std::make_unique<spectrae::adapters::engine_native::NativeShaderEngine>());
    pipeline->engine_switch = engine.get();
    pipeline->engine = std::make_unique<desktop::MeteredEngine>(std::move(engine), app.engine_work);
    pipeline->session = std::make_unique<spectrae::app::Session>(
        pipeline->clock, &app.demo_audio, pipeline->engine.get(), pipeline->repository.get(),
        nullptr, nullptr, director_config(app, seed));
    desktop::apply_settings(pipeline->session->director(), app.controller.settings());
    spectrae::app::Director& director = pipeline->session->director();
    director.set_on_preset_broken([&app](const spectrae::core::PresetMetadata& preset) {
      const std::string& label = preset.name.empty() ? preset.id : preset.name;
      app.controller.show_status_message(
          spectrae::ui::words::kCouldNotLoad.in(app.controller.state().language, {label}));
    });
    // With every preset hidden or skipped the stack is fine: Spectrum bars plays then.
    // On first run, defer picking the first preset until the warning is accepted.
    const bool first_run = app.controller.state().screen == spectrae::ui::UiScreen::FirstRun;
    if (!pipeline->session->start() ||
        (!first_run && !director.next_preset() && director.current_preset() == nullptr)) {
      SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                  "spectrae: ProjectMEngine could not load any preset from pack");
      return false;
    }
    app.projectm = std::move(pipeline);
    return true;
  } catch (const std::exception& e) {
    SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "spectrae: ProjectMEngine init failed: %s", e.what());
    return false;
  }
#else
  (void)app;
  return false;
#endif
}

bool start_projectm_pipeline(App& app) {
  if (!build_projectm_pipeline(app)) {
    return false;
  }
  show_pipeline(app, EngineKind::ProjectM);
  const spectrae::core::PresetMetadata* current = app.session().director().current_preset();
  SDL_Log("spectrae: active engine ProjectMEngine (pack=%s, preset=%s)", app.pack.version.c_str(),
          current != nullptr ? current->id.c_str() : "-");
  return true;
}

void activate_engine_with_fallback(App& app, EngineKind desired) {
  if (desired != EngineKind::ProjectM || !start_projectm_pipeline(app)) {
    if (desired == EngineKind::ProjectM) {
      SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                  "spectrae: falling back from ProjectMEngine to NativeShaderEngine");
    }
    if (!start_native_pipeline(app)) {
      throw std::runtime_error("NativeShaderEngine failed to load any built-in preset");
    }
  }
  app.has_active_engine = true;
}

// The projectM stack failed while rendering and could not recover: free it, and show the native
// engine until the next start.
void fall_back_to_native(App& app) {
  app.drop_pipeline(app.projectm);
  ++app.prior_engine_switches;
  activate_engine_with_fallback(app, EngineKind::Native);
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
  spectrae::ui::Viewport viewport{.name = "android",
                                  .width = w,
                                  .height = h,
                                  .density_scale = app.density,
                                  .text_scale = app.display.text_scale,
                                  .reduced_motion = app.display.reduced_motion};
  viewport = android::fit_television(viewport, app.television);
  app.density = viewport.density_scale;
  int window_w = 0;
  int window_h = 0;
  SDL_Rect safe{};
  if (SDL_GetWindowSize(app.window, &window_w, &window_h) && window_w > 0 &&
      SDL_GetWindowSafeArea(app.window, &safe)) {
    if (std::exchange(app.insets_stale, false)) {
      app.bars_and_cutout = read_bars_and_cutout();
    }
    viewport.insets = android::layout_insets(
        spectrae::ui::safe_area_insets(window_w, window_h, safe.x, safe.y, safe.w, safe.h,
                                       static_cast<float>(w) / static_cast<float>(window_w)),
        app.bars_and_cutout);
  }
  if (viewport.insets != app.controller.viewport().insets) {
    SDL_Log("spectrae: insets left=%.0f top=%.0f right=%.0f bottom=%.0f text_scale=%.2f",
            static_cast<double>(viewport.insets.left), static_cast<double>(viewport.insets.top),
            static_cast<double>(viewport.insets.right), static_cast<double>(viewport.insets.bottom),
            static_cast<double>(viewport.text_scale));
  }
  app.controller.set_viewport(viewport);
}

// SDL's safe area covers the insets Android reports for its Back and Home gestures, so strokes are
// checked against all of it, unlike the layout.
bool from_system_edge(const App& app, android::TouchPoint at) {
  android::EdgeInsets insets;
  SDL_Rect safe{};
  int w = 0;
  int h = 0;
  if (SDL_GetWindowSafeArea(app.window, &safe) && SDL_GetWindowSize(app.window, &w, &h) && w > 0 &&
      h > 0) {
    const float sx = static_cast<float>(app.width) / static_cast<float>(w);
    const float sy = static_cast<float>(app.height) / static_cast<float>(h);
    insets = {static_cast<float>(safe.x) * sx, static_cast<float>(safe.y) * sy,
              static_cast<float>(w - safe.x - safe.w) * sx,
              static_cast<float>(h - safe.y - safe.h) * sy};
  }
  return android::in_system_gesture_area(at, app.width, app.height, insets, app.density);
}

// Copies the capture mode into the overlay text: label, and a banner only after a downgrade.
void refresh_audio_status(App& app) {
  if (app.demo_audio.demo()) {
    app.controller.set_audio_label("AUDIO: SYNTHETIC");
    app.controller.set_audio_banner({});
    return;
  }
  AndroidAudioSource* source = g_audio.load(std::memory_order_acquire);
  if (source == nullptr) {
    app.controller.set_audio_label("AUDIO: STARTING");
    app.controller.set_audio_banner({});
    return;
  }
  app.controller.set_audio_label(std::string(source->audio_source_label()));
  app.controller.set_audio_banner(std::string(source->status_banner()));
}

void handle_host_request(App& app, desktop::HostRequest request) {
  switch (request) {
  case desktop::HostRequest::RequestAudioPermission:
    call_activity_void("requestAudioPermission");
    break;
  case desktop::HostRequest::StartDemoBeat:
    app.demo_audio.set_demo(true);
    // The microphone does not record behind the demo beat.
    if (AndroidAudioSource* source = g_audio.load(std::memory_order_acquire);
        source != nullptr && source->capture_mode() == AndroidCaptureMode::Microphone) {
      call_activity_void("useDevice");
    }
    refresh_audio_status(app);
    break;
  case desktop::HostRequest::AllowAudioAccess:
    call_activity_void("allowAudioAccess");
    break;
  case desktop::HostRequest::UseDevice:
    app.demo_audio.set_demo(false);
    call_activity_void("useDevice");
    refresh_audio_status(app);
    break;
  case desktop::HostRequest::UseMicrophone:
    app.demo_audio.set_demo(false);
    call_activity_void("useMicrophone");
    refresh_audio_status(app);
    break;
  case desktop::HostRequest::LeaveDemoBeat:
    app.demo_audio.set_demo(false);
    refresh_audio_status(app);
    break;
  case desktop::HostRequest::ImportVisuals:
    call_activity_void("openImportPicker");
    break;
  case desktop::HostRequest::ExportLiked:
    call_activity_void("openExportPicker");
    break;
  case desktop::HostRequest::OpenSourceCode:
  case desktop::HostRequest::OpenPrivacyPolicy:
    if (!SDL_OpenURL(request == desktop::HostRequest::OpenSourceCode
                         ? spectrae::ui::kSourceUrl.data()
                         : spectrae::ui::kPrivacyPolicyUrl.data())) {
      app.controller.show_status_message(spectrae::ui::words::kNoBrowser);
    }
    break;
  case desktop::HostRequest::None:
  case desktop::HostRequest::Quit:
  case desktop::HostRequest::ApplyFullscreen:
    break;
  }
}

void log_stats(App& app) {
  const spectrae::app::SessionStats stats = app.session().stats();
  const spectrae::core::PresetMetadata* preset = app.session().director().current_preset();
  AndroidAudioSource* source = g_audio.load(std::memory_order_acquire);
  const auto audio =
      source != nullptr ? source->stats() : spectrae::adapters::audio_android::AndroidAudioStats{};
  SDL_Log("spectrae: %s frames=%llu fps=%.1f viewport=%ux%u scale=%.2f "
          "preset=%s overlay=%d audio=\"%s\" banner=\"%s\" pushed=%llu read=%llu",
          engine_log_name(app.active().shown_engine()),
          static_cast<unsigned long long>(stats.frames_rendered), app.smoothed_fps, app.width,
          app.height, static_cast<double>(stats.current_scale),
          preset != nullptr ? preset->id.c_str() : "-",
          app.controller.state().overlay_visible() ? 1 : 0,
          app.controller.state().audio_source_label.c_str(),
          app.controller.state().audio_status_banner.c_str(),
          static_cast<unsigned long long>(audio.pushed_frames),
          static_cast<unsigned long long>(audio.read_frames));
}

void tick_with_fallback(App& app, const spectrae::ports::RenderTarget& target) {
  const spectrae::ports::RenderTarget output{target.framebuffer, app.width, app.height};
  // A selftest has to report a visual that fails, not play on without it.
  if (app.selftest || app.active_engine != EngineKind::ProjectM) {
    app.session().tick(output, app.frame_cost_ms);
    return;
  }
  const auto log_warning = [](const std::string& text) {
    SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "spectrae: %s", text.c_str());
  };
  if (!desktop::tick_with_recovery(app.session(), output, app.frame_cost_ms, log_warning)) {
    log_warning("falling back to NativeShaderEngine until the next start");
    fall_back_to_native(app);
    app.session().tick(output);
  }
}

void draw_overlay(App& app) {
  const auto start = std::chrono::steady_clock::now();
  const desktop::GlOverlayRenderer::Stats before = app.overlay->stats();
  const std::uint64_t decoded_before = app.thumbnails ? app.thumbnails->decoded() : 0U;
  app.overlay->set_frame({0, app.width, app.height}, app.controller.revision());
  app.overlay->render_overlay(app.controller.state(), app.controller.viewport(),
                              app.controller.input_mode());
  const desktop::GlOverlayRenderer::Stats& after = app.overlay->stats();
  android::FrameWork& work = app.frame_work;
  work.upload_ms = after.image_upload_ms - before.image_upload_ms;
  work.overlay_ms = desktop::elapsed_ms(start) - work.upload_ms;
  work.image_uploads = after.image_uploads - before.image_uploads;
  work.images_decoded = app.thumbnails ? app.thumbnails->decoded() - decoded_before : 0U;
  if (after.atlas_overflows > before.atlas_overflows) {
    SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                "spectrae: overlay glyph atlas full; some glyphs or icons were dropped");
  }
}

// Everything that needs only the context and the viewport; the engines come after it.
void create_gl_objects(App& app) {
  app.overlay = std::make_unique<desktop::GlOverlayRenderer>(app.thumbnails.get());
  app.gpu_timer = std::make_unique<desktop::GpuFrameTimer>();
  if (!app.selftest && !app.imported_dir.empty()) {
    app.thumbnail_capturer = std::make_unique<desktop::ThumbnailCapturer>(app.imported_dir);
  }
  app.internal =
      std::make_unique<spectrae::adapters::render_gl::OffscreenFramebuffer>(app.width, app.height);
}

// Android may take the GL context away while the app is in the background. SDL has made a new one
// current by now, and every GL object of the old one is gone.
void rebuild_after_lost_context(App& app) {
  SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "spectrae: GL context lost, rebuilding");
  const EngineKind engine = app.active_engine;
  std::string saved_preset_id;
  bool saved_locked = false;
  if (app.has_active_engine) {
    const spectrae::app::Director& director = app.session().director();
    if (const spectrae::core::PresetMetadata* current = director.current_preset()) {
      saved_preset_id = current->id;
    }
    saved_locked = director.is_locked();
  }
  app.release_gl();
  while (glGetError() != GL_NO_ERROR) { // Deleting a program the new context does not know.
  }
  app.gl = SDL_GL_GetCurrentContext();
  create_gl_objects(app);
  activate_engine_with_fallback(app, engine);
  if (app.active_engine == engine && app.has_active_engine) {
    spectrae::app::Director& director = app.session().director();
    const bool restored = !saved_preset_id.empty() && director.select_preset(saved_preset_id);
    if (saved_locked && (restored || saved_preset_id.empty()) && !director.is_locked()) {
      director.toggle_lock();
    }
  }
}

// One engine frame on the swapchain, measured for the governor, with the overlay on top.
void render_visual(App& app, double dt) {
  // No glFinish: GPU time comes from timer queries read frames later, CPU time from the tick.
  app.frame_cost.add_gpu_sample(app.gpu_timer->poll());
  app.gpu_timer->begin();
  const float scale_before = app.session().director().latest_resolution().scale;
  const std::uint64_t switches_before = app.engine_switches();
  const spectrae::ports::RenderTarget target = app.internal->target();
  const std::uint64_t tick_start = SDL_GetTicksNS();
  tick_with_fallback(app, target);
  const double tick_ms = static_cast<double>(SDL_GetTicksNS() - tick_start) * 1e-6;
  const spectrae::app::Dimensions dims =
      app.session().director().internal_dimensions(app.width, app.height);
  if (app.thumbnail_capturer && !app.transfers->importing()) {
    if (const auto captured =
            app.thumbnail_capturer->tick(app.session().director().current_preset(), dt,
                                         target.framebuffer, dims.width, dims.height)) {
      app.session().director().set_preset_thumbnail(captured->preset_id,
                                                    captured->thumbnail_rel_path);
      if (app.thumbnails) {
        app.thumbnails->invalidate(captured->thumbnail_rel_path);
      }
    }
  }
  desktop::GlCompositor::blit(target.framebuffer, dims.width, dims.height, 0, app.width,
                              app.height);
  if (app.selftest) {
    const auto start = std::chrono::steady_clock::now();
    if (app.selftest->sample(app.width, app.height)) {
      app.frame_work.probe_ms = desktop::elapsed_ms(start);
    }
  }
  if (app.controller.state().has_content()) {
    draw_overlay(app);
  }
  app.gpu_timer->end();
  if (app.controller.settings().frame_limit_fps != 0) {
    // The query's end must reach the GPU before the limiter sleeps, or the sleep counts as GPU
    // time. Presenting usually flushes, but not on every driver.
    glFlush();
  }
  app.frame_cost_ms = app.frame_cost.cost_ms(tick_ms);
  if (app.engine_switches() != switches_before ||
      app.session().director().latest_resolution().scale != scale_before) {
    // Frames still in flight ran at the old scale (or on the engine before a switch): fed to
    // the new scale's governor window, heavy ones would trigger a second, cascading step-down.
    app.discard_frame_cost();
  }
}

// Sleeps for the frame limit, once a frame is presented: outside every measured part of the frame,
// and right before SDL delivers the next events, so input is never older than the frame it changes.
void limit_frame_rate(App& app) {
  const int limit = app.controller.settings().frame_limit_fps;
  double refresh_hz = 0.0;
  if (limit != 0) {
    if (const SDL_DisplayMode* mode =
            SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(app.window))) {
      refresh_hz = static_cast<double>(mode->refresh_rate);
    }
  }
  app.pacer.set_limit(limit, refresh_hz);
  if (const std::uint64_t wait_ns = app.pacer.sleep_ns(SDL_GetTicksNS()); wait_ns > 0U) {
    SDL_DelayNS(wait_ns);
  }
}

// Hands the files chosen in the system's pickers to the background thread, and shows what is done.
void run_transfers(App& app) {
  PendingTransfers chosen = take_pending_transfers();
  app.transfers->import_files(std::move(chosen.imports));
  if (chosen.export_fd.get() >= 0) {
    app.transfers->export_to_fd(std::move(chosen.export_fd),
                                app.session().director().catalog().presets());
  }
  if (const auto done =
          app.transfers->tick(app.session().director(), app.controller.state().language)) {
    if (!done->error.empty()) {
      SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "spectrae: import or export failed: %s",
                  done->error.c_str());
    }
    app.controller.show_status_message(done->message);
  }
  if (!app.preferences->tick()) {
    app.controller.show_status_message(spectrae::ui::words::kCouldNotSaveLikes);
  }
}

SDL_AppResult render_frame(App& app) {
  const auto frame_start = std::chrono::steady_clock::now();
  const desktop::EngineWork engine_before = app.engine_work;
  app.frame_work = {};
  if (app.context_lost) {
    app.context_lost = false;
    rebuild_after_lost_context(app);
  }
  if (app.selftest) {
    const auto input_start = std::chrono::steady_clock::now();
    const double load_ms_before = app.engine_work.load_ms;
    app.selftest->test().before_frame(app.controller);
    app.frame_work.input_ms =
        desktop::elapsed_ms(input_start) - (app.engine_work.load_ms - load_ms_before);
  }

  const std::uint64_t now = SDL_GetTicksNS();
  double dt = static_cast<double>(now - app.last_frame_ns) * 1e-9;
  app.last_frame_ns = now;
  if (dt > kMaxFrameSeconds) {
    dt = 0.0;
  }
  if (dt > 0.0) {
    // Two frames in the same tick would give a huge instantaneous rate; cap it.
    app.smoothed_fps = app.smoothed_fps * 0.9 + std::min(1.0 / dt, kMaxInstantFps) * 0.1;
  }
  if (const std::uint64_t seq = g_audio_permission_seq.load(std::memory_order_acquire);
      seq != app.seen_permission_seq) {
    app.seen_permission_seq = seq;
    app.controller.set_audio_permission_granted(
        g_audio_permission_granted.load(std::memory_order_acquire));
  }
  // Capture switches on Android's side and takes a moment, so the overlay follows what it reports.
  AndroidAudioSource* const audio = g_audio.load(std::memory_order_acquire);
  const AndroidCaptureMode capture_mode =
      audio != nullptr ? audio->capture_mode() : AndroidCaptureMode::None;
  if (capture_mode != app.seen_capture_mode) {
    app.seen_capture_mode = capture_mode;
    // A microphone that starts during the demo beat was chosen with its launcher shortcut.
    if (capture_mode == AndroidCaptureMode::Microphone) {
      handle_host_request(app, app.controller.exit_demo_mode());
    }
    refresh_audio_status(app);
  }
  if (!app.selftest) {
    for (const desktop::HostRequest request : g_accessibility.apply_actions(app.controller)) {
      handle_host_request(app, request);
    }
  }
  android::touch_tick(app.controller, app.touch, now, app.density);
  run_transfers(app);
  app.controller.tick(dt);
  if (!app.selftest) {
    const android::AccessibilityBridge::Update update = g_accessibility.update(app.controller);
    if (update.nodes_changed || !update.announcement.empty()) {
      notify_accessibility(update.announcement);
    }
  }
  app.keeper->update(app.controller.settings());
  app.keeper->tick(dt);
  refresh_viewport(app);

  app.overlay_stats_age += dt;
  if (app.overlay_stats_age >= kOverlayStatsSeconds) {
    app.overlay_stats_age = 0.0;
    app.insets_stale = true; // In case they moved without an event that says so.
    refresh_audio_status(app);
    app.controller.set_frame_stats(static_cast<float>(app.smoothed_fps),
                                   app.session().director().latest_resolution().scale);
  }

  if (app.controller.visual_covered()) {
    // The overlay is opaque: no engine frame, and nothing for the governor to learn from.
    app.session().tick_covered();
    app.discard_frame_cost();
    draw_overlay(app);
  } else {
    render_visual(app, dt);
  }
  app.frame_work.cpu_ms = desktop::elapsed_ms(frame_start);
  const auto swap_start = std::chrono::steady_clock::now();
  if (!SDL_GL_SwapWindow(app.window)) {
    SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "spectrae: SDL_GL_SwapWindow: %s", SDL_GetError());
  }
  app.frame_work.swap_ms = desktop::elapsed_ms(swap_start);
  // Swap to swap, so that the work of this frame is inside its own interval, and unclamped: a stall
  // is what the selftest has to see.
  const std::uint64_t presented = SDL_GetTicksNS();
  const double interval = static_cast<double>(presented - app.last_present_ns) * 1e-9;
  app.last_present_ns = presented;
  ++app.frames;

  app.log_age += dt;
  if (app.frames == 1 || app.log_age >= kLogStatsSeconds) {
    app.log_age = 0.0;
    log_stats(app);
  }
  if (app.selftest) {
    android::FrameWork& work = app.frame_work;
    work.preset_loads = app.engine_work.preset_loads - engine_before.preset_loads;
    work.load_ms = app.engine_work.load_ms - engine_before.load_ms;
    work.engine_ms = app.engine_work.render_ms - engine_before.render_ms;
    work.screen = app.controller.state().screen;
    work.engine_switches = app.engine_switches();
    work.scale = static_cast<double>(app.session().director().latest_resolution().scale);
    const SDL_DisplayMode* mode = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(app.window));
    const bool quit = app.selftest->end_frame(
        {.director = app.session().director(),
         .audio = g_audio.load(std::memory_order_acquire),
         .engine = engine_report_name(app.active().shown_engine()),
         .engine_switches = app.engine_switches(),
         .interval_seconds = interval,
         .render_ms = app.frame_cost_ms,
         .presets_loaded = app.presets_loaded(),
         .width = app.width,
         .height = app.height,
         .display_hz = mode != nullptr ? static_cast<double>(mode->refresh_rate) : 0.0,
         .overlay_visible = app.controller.state().overlay_visible(),
         .work = work});
    return quit ? SDL_APP_SUCCESS : SDL_APP_CONTINUE;
  }
  limit_frame_rate(app);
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

extern "C" JNIEXPORT void JNICALL
Java_io_github_bert0ns_spectrae_SpectraeActivity_nativeSetAudioPermission(JNIEnv*, jclass,
                                                                          jboolean granted) {
  g_audio_permission_granted.store(granted == JNI_TRUE, std::memory_order_release);
  g_audio_permission_seq.fetch_add(1U, std::memory_order_release);
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_bert0ns_spectrae_ScreenReaderBridge_nativeSetScreenReader(JNIEnv*, jclass,
                                                                         jboolean active) {
  g_accessibility.set_active(active == JNI_TRUE);
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_bert0ns_spectrae_ScreenReaderBridge_nativeAccessibilityAction(JNIEnv*, jclass,
                                                                             jint virtual_id,
                                                                             jint action) {
  if (action >= 0 && action <= static_cast<jint>(android::AccessibilityAction::ScrollBackward)) {
    g_accessibility.queue_action(virtual_id, static_cast<android::AccessibilityAction>(action));
  }
}

// The nodes as {int[], String[]}: per node its virtual id, role, selected, focused, actions, and
// bounds (left, top, right, bottom), then its label. Null on failure.
extern "C" JNIEXPORT jobjectArray JNICALL
Java_io_github_bert0ns_spectrae_ScreenReaderBridge_nativeAccessibilityNodes(JNIEnv* env, jclass) {
  // Kotlin's ScreenReaderBridge mirrors these values; change both together.
  constexpr std::size_t kIntsPerNode = 9;
  static_assert(static_cast<int>(android::AccessibilityRole::Button) == 0);
  static_assert(static_cast<int>(android::AccessibilityRole::Text) == 1);
  static_assert(static_cast<int>(android::AccessibilityRole::Slider) == 2);
  static_assert(static_cast<int>(android::AccessibilityRole::List) == 3);
  static_assert(android::kAccessibilityClick == 1U);
  static_assert(android::kAccessibilityFocus == 2U);
  static_assert(android::kAccessibilityScrollForward == 4U);
  static_assert(android::kAccessibilityScrollBackward == 8U);
  static_assert(static_cast<int>(android::AccessibilityAction::Click) == 0);
  static_assert(static_cast<int>(android::AccessibilityAction::Focus) == 1);
  static_assert(static_cast<int>(android::AccessibilityAction::ScrollForward) == 2);
  static_assert(static_cast<int>(android::AccessibilityAction::ScrollBackward) == 3);
  const std::vector<android::AccessibilityNode> nodes = g_accessibility.nodes();
  std::vector<jint> ints;
  ints.reserve(nodes.size() * kIntsPerNode);
  for (const android::AccessibilityNode& node : nodes) {
    ints.insert(ints.end(),
                {node.virtual_id, static_cast<jint>(node.role), node.selected ? 1 : 0,
                 node.focused ? 1 : 0, static_cast<jint>(node.actions), node.bounds.left,
                 node.bounds.top, node.bounds.right, node.bounds.bottom});
  }
  const auto count = static_cast<jsize>(nodes.size());
  jclass object_class = env->FindClass("java/lang/Object");
  jclass string_class = env->FindClass("java/lang/String");
  if (threw(env) || object_class == nullptr || string_class == nullptr) {
    return nullptr;
  }
  jintArray packed = env->NewIntArray(static_cast<jsize>(ints.size()));
  jobjectArray labels = env->NewObjectArray(count, string_class, nullptr);
  jobjectArray result = env->NewObjectArray(2, object_class, nullptr);
  if (threw(env) || packed == nullptr || labels == nullptr || result == nullptr) {
    return nullptr;
  }
  env->SetIntArrayRegion(packed, 0, static_cast<jsize>(ints.size()), ints.data());
  for (jsize i = 0; i < count; ++i) {
    jstring label = env->NewStringUTF(nodes[static_cast<std::size_t>(i)].label.c_str());
    if (threw(env) || label == nullptr) {
      return nullptr;
    }
    env->SetObjectArrayElement(labels, i, label);
    env->DeleteLocalRef(label);
  }
  env->SetObjectArrayElement(result, 0, packed);
  env->SetObjectArrayElement(result, 1, labels);
  return threw(env) ? nullptr : result;
}

// Both return whether the files were taken. The caller closes its own descriptors either way.
extern "C" JNIEXPORT jboolean JNICALL
Java_io_github_bert0ns_spectrae_SpectraeActivity_nativeOnImportFiles(JNIEnv* env, jclass,
                                                                     jintArray fds_arr,
                                                                     jobjectArray names_arr) {
  try {
    if (fds_arr == nullptr || names_arr == nullptr) {
      return JNI_FALSE;
    }
    const jsize count = env->GetArrayLength(fds_arr);
    if (count <= 0 || env->GetArrayLength(names_arr) != count) {
      return JNI_FALSE;
    }
    std::vector<jint> fds(static_cast<std::size_t>(count));
    env->GetIntArrayRegion(fds_arr, 0, count, fds.data());
    if (threw(env)) {
      return JNI_FALSE;
    }
    std::vector<ImportFile> batch;
    batch.reserve(fds.size());
    for (jsize i = 0; i < count; ++i) {
      auto name = unless_threw(env, static_cast<jstring>(env->GetObjectArrayElement(names_arr, i)));
      batch.push_back({duplicate(fds[static_cast<std::size_t>(i)]),
                       take_string(env, name).value_or("preset.milk")});
    }
    const std::lock_guard lock(g_transfer_mutex);
    if (!g_transfers_open) {
      return JNI_FALSE;
    }
    std::vector<ImportFile>& imports = g_pending_transfers.imports;
    imports.reserve(imports.size() + batch.size()); // All of the batch or nothing.
    std::ranges::move(batch, std::back_inserter(imports));
    return JNI_TRUE;
  } catch (...) {
    SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "spectrae: could not take the files to import");
    return JNI_FALSE;
  }
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_github_bert0ns_spectrae_SpectraeActivity_nativeOnExportFile(JNIEnv* env, jclass, jint fd,
                                                                    jstring document) {
  try {
    OwnedFd file = duplicate(fd);
    std::optional<std::string> uri = take_string(env, document);
    const std::lock_guard lock(g_transfer_mutex);
    if (!g_transfers_open || file.get() < 0 || !uri || g_pending_transfers.export_fd.get() >= 0) {
      return JNI_FALSE;
    }
    g_pending_transfers.export_fd = std::move(file);
    g_pending_transfers.export_document = std::move(*uri);
    return JNI_TRUE;
  } catch (...) {
    SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "spectrae: could not take the export file");
    return JNI_FALSE;
  }
}

SDL_AppResult SDL_AppInit(void** appstate, int argc, char* argv[]) {
  // Android can restart the app in the same process; the bridge must not carry the last run's
  // nodes.
  g_accessibility.reset();
  {
    const std::lock_guard lock(g_transfer_mutex);
    g_transfers_open = true;
  }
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
    app->display = read_display_settings();
    app->television = detect_television();
    SDL_Log("spectrae: television=%d", app->television ? 1 : 0);
    refresh_viewport(*app);
    prepare_preset_pack(*app);
    start_transfers(*app);
    create_gl_objects(*app);
    SDL_Log("spectrae: GPU frame timer %s",
            app->gpu_timer->supported() ? "on (GL_EXT_disjoint_timer_query)" : "off (CPU only)");
    app->audio.selftest = app->selftest ? &app->selftest->test() : nullptr;
    app->controller.set_input_mode(app->television ? spectrae::ui::InputMode::DPad
                                                   : spectrae::ui::InputMode::Touch);
    // docs/ui/spec.md lists no microphone on a TV.
    app->controller.set_microphone_supported(!app->television &&
                                             call_activity_bool("hasMicrophone"));
    with_activity([&app](JNIEnv* env, jobject activity) {
      app->controller.set_media_control(&app->media.emplace(env, activity));
    });
    app->controller.set_language(desktop::system_language());
    load_settings(*app);
    app->controller.set_app_info(desktop::load_app_info(
        [](std::string_view name) { return read_apk_asset("licenses/" + std::string(name)); }));
    if (!app->selftest) {
      app->controller.set_no_sound_enabled(true);
      app->controller.show_first_run_if_needed();
      app->seen_permission_seq = g_audio_permission_seq.load(std::memory_order_acquire);
      if (app->seen_permission_seq > 0U) {
        app->controller.set_audio_permission_granted(
            g_audio_permission_granted.load(std::memory_order_acquire));
      }
    }
    const std::string_view selftest_engine =
        app->selftest ? std::string_view(app->selftest->test().options().engine) : "auto";
    if (selftest_engine == "native") {
      activate_engine_with_fallback(*app, EngineKind::Native);
    } else if (selftest_engine == "projectm") {
      if (!start_projectm_pipeline(*app)) {
        throw std::runtime_error("ProjectMEngine unavailable for --engine projectm");
      }
      app->has_active_engine = true;
    } else {
      activate_engine_with_fallback(*app, EngineKind::ProjectM);
    }
    refresh_audio_status(*app);
  } catch (const std::exception& e) {
    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "spectrae: init failed: %s", e.what());
    if (app->selftest) {
      app->selftest->fail(std::string("init failed: ") + e.what());
    }
    app->audio.selftest = nullptr;
    app->selftest.reset();
    app->release_gl();
    SDL_GL_DestroyContext(app->gl);
    SDL_DestroyWindow(app->window);
    return SDL_APP_FAILURE;
  }
  app->last_frame_ns = SDL_GetTicksNS();
  app->last_present_ns = app->last_frame_ns;
  *appstate = app.release();
  return SDL_APP_CONTINUE;
}

SDL_AppResult SDL_AppEvent(void* appstate, SDL_Event* event) {
  App& app = *static_cast<App*>(appstate);
  desktop::HostRequest request = desktop::HostRequest::None;
  // Stray input must not change what a selftest run renders.
  if (app.selftest &&
      (event->type == SDL_EVENT_FINGER_DOWN || event->type == SDL_EVENT_FINGER_UP ||
       event->type == SDL_EVENT_FINGER_MOTION || event->type == SDL_EVENT_KEY_DOWN)) {
    return SDL_APP_CONTINUE;
  }
  switch (event->type) {
  case SDL_EVENT_QUIT:
  case SDL_EVENT_TERMINATING:
    return SDL_APP_SUCCESS;
  case SDL_EVENT_WILL_ENTER_BACKGROUND:
    app.paused = true;
    android::touch_cancel(app.controller, app.touch);
    flush_settings(app);
    break;
  case SDL_EVENT_DID_ENTER_FOREGROUND:
    app.paused = false;
    app.display = read_display_settings();
    app.insets_stale = true;
    app.last_frame_ns = SDL_GetTicksNS();
    app.last_present_ns = app.last_frame_ns;
    app.discard_frame_cost();
    break;
  case SDL_EVENT_LOCALE_CHANGED:
    app.controller.set_language(desktop::system_language());
    break;
  case SDL_EVENT_WINDOW_FOCUS_GAINED:
    // The font size can change under the app, from the quick settings or in split screen.
    app.display = read_display_settings();
    app.insets_stale = true;
    break;
  case SDL_EVENT_WINDOW_SAFE_AREA_CHANGED:
  case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
  case SDL_EVENT_DISPLAY_ORIENTATION: // A half turn may move a cutout and nothing else.
    app.insets_stale = true;
    break;
  case SDL_EVENT_RENDER_DEVICE_RESET:
    app.context_lost = true;
    break;
  case SDL_EVENT_FINGER_DOWN: {
    const android::TouchPoint at{event->tfinger.x * static_cast<float>(app.width),
                                 event->tfinger.y * static_cast<float>(app.height)};
    android::touch_down(app.controller, app.touch, event->tfinger.fingerID, at,
                        event->tfinger.timestamp, app.density, from_system_edge(app, at));
    break;
  }
  case SDL_EVENT_FINGER_MOTION: {
    const android::TouchPoint at{event->tfinger.x * static_cast<float>(app.width),
                                 event->tfinger.y * static_cast<float>(app.height)};
    android::touch_motion(app.controller, app.touch, event->tfinger.fingerID, at,
                          event->tfinger.timestamp, app.density);
    break;
  }
  case SDL_EVENT_FINGER_UP: {
    const android::TouchPoint at{event->tfinger.x * static_cast<float>(app.width),
                                 event->tfinger.y * static_cast<float>(app.height)};
    request = android::touch_up(app.controller, app.touch, event->tfinger.fingerID, at,
                                event->tfinger.timestamp, app.density);
    break;
  }
  case SDL_EVENT_FINGER_CANCELED:
    android::touch_cancel(app.controller, app.touch);
    break;
  case SDL_EVENT_KEY_DOWN:
    if (app.television) {
      const android::TvPress press =
          android::press_tv_key(app.controller, event->key.raw, event->key.repeat);
      if (press.player_key && app.media) {
        app.media->send_key(*press.player_key);
      }
      request = press.request;
    } else if (event->key.key == SDLK_AC_BACK || event->key.key == SDLK_ESCAPE) {
      // Back closes the sheet, then hides the controls, then leaves the app.
      request = app.controller.handle_key(desktop::Key::Escape);
    }
    break;
  default:
    break;
  }
  handle_host_request(app, request);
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
  PendingTransfers chosen = close_pending_transfers();
  auto* app = static_cast<App*>(appstate);
  // The stack that knows what is liked: none after a failed start or a failed engine.
  const EnginePipeline* stack = nullptr;
  if (app != nullptr) {
    stack = app->projectm ? app->projectm.get() : app->native.get();
  }
  if (chosen.export_fd.get() >= 0 && stack == nullptr) {
    discard_export(chosen.export_document);
  }
  if (app == nullptr) {
    return;
  }
  SDL_Log("spectrae: quit (result %d) after %llu frames", static_cast<int>(result),
          static_cast<unsigned long long>(app->frames));
  g_accessibility.reset();
  SDL_GL_MakeCurrent(app->window, app->gl);
  const bool selftest = app->selftest != nullptr;
  if (chosen.export_fd.get() >= 0 && stack != nullptr) {
    app->transfers->export_to_fd(std::move(chosen.export_fd),
                                 stack->session->director().catalog().presets());
  }
  app->transfers.reset(); // Finishes the exports.
  flush_settings(*app);
  app->audio.selftest = nullptr;
  app->selftest.reset();
  app->release_gl();
  SDL_GL_DestroyContext(app->gl);
  SDL_DestroyWindow(app->window);
  delete app;
  if (selftest) {
    SDL_Log("spectrae-selftest: exit result=%s", result == SDL_APP_SUCCESS ? "clean" : "failure");
  }
}
