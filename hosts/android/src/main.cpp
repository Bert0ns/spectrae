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
#include "ports/i_audio_source.hpp"
#include "ports/i_preset_repository.hpp"
#include "ports/i_visualizer_engine.hpp"
#include "selftest_driver.hpp"
#include "shell/app_info.hpp"
#include "shell/background_images.hpp"
#include "shell/controller.hpp"
#include "shell/engine_stack.hpp"
#include "shell/gl_compositor.hpp"
#include "shell/gl_overlay_renderer.hpp"
#include "shell/host_support.hpp"
#include "shell/preferences_keeper.hpp"
#include "shell/settings_keeper.hpp"
#include "shell/system_language.hpp"
#include "shell/thumbnail_capturer.hpp"
#include "shell/visual_transfers.hpp"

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
using spectrae::shell::EngineKind;
namespace shell = spectrae::shell;
namespace android = spectrae::hosts::android;

constexpr std::uint32_t kSampleRate = 48000; // AudioCapture.kt creates its source with these.
constexpr std::uint32_t kChannels = 2;
// FPS and scale readout cadence; each update that changes the text lays the overlay out again.
constexpr double kOverlayStatsSeconds = 1.0;
constexpr double kLogStatsSeconds = 5.0;
// Longer frame gaps (the app was paused) do not advance the overlay timer or the FPS estimate.
constexpr double kMaxFrameSeconds = 0.25;
// A fixed preset order, so every selftest run renders the same thing.
constexpr std::uint64_t kSelftestSeed = 39;
constexpr std::string_view kBundledPackAssetPrefix = "presets";

const char* engine_log_name(EngineKind kind) {
  return kind == EngineKind::ProjectM ? "ProjectMEngine" : "NativeShaderEngine";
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

struct App;
std::optional<shell::EngineStackParts> stack_parts(App& app, EngineKind kind);
void show_director(App& app, spectrae::app::Director* director);

void log_warning(const std::string& text) {
  SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "spectrae: %s", text.c_str());
}

struct App {
  SDL_Window* window = nullptr;
  bool television = false; // The TV layout and the remote instead of touch.
  DisplaySettings display;
  // What read_bars_and_cutout() said, read again only when `insets_stale`.
  std::optional<android::EdgeInsets> bars_and_cutout;
  bool insets_stale = true;
  SDL_GLContext gl = nullptr;

  SharedAudioSource audio;
  shell::DemoAudioSource demo_audio{&audio};
  std::uint64_t seen_permission_seq = 0;
  AndroidCaptureMode seen_capture_mode = AndroidCaptureMode::None;
  std::optional<spectrae::adapters::media_android::AndroidMediaControl> media;
  shell::Controller controller{true};
  android::TouchTracker touch;

  android::PackExtractResult pack;
  std::unique_ptr<shell::BackgroundImages> thumbnails; // Null without a pack.
  std::filesystem::path preferences_path;
  std::filesystem::path imported_dir;
  std::unique_ptr<shell::PreferencesKeeper> preferences; // Outlives every engine stack.
  std::unique_ptr<shell::VisualTransfers> transfers;     // Created by start_transfers().
  std::unique_ptr<shell::SettingsKeeper> keeper; // Created by load_settings(), before any engine.
  shell::EngineWork engine_work;                 // Of every engine stack, for the selftest.
  android::FrameWork frame_work;                 // Of the frame being rendered, for the selftest.

  // GL objects: built and destroyed with the context current.
  std::unique_ptr<shell::GlOverlayRenderer> overlay;
  std::unique_ptr<shell::FrameCostMeter> frame_cost;
  std::unique_ptr<shell::ThumbnailCapturer> thumbnail_capturer;
  std::unique_ptr<spectrae::adapters::render_gl::OffscreenFramebuffer> internal;
  std::optional<shell::SteadyClock> stack_clock; // Starts again with every engine stack.
  shell::EngineStack stack{
      [this](EngineKind kind) { return stack_parts(*this, kind); },
      {.on_director = [this](spectrae::app::Director* director) { show_director(*this, director); },
       .log_warning = &log_warning,
       .native_name = "NativeShaderEngine"}};
  std::unique_ptr<android::SelftestDriver> selftest; // Null outside `./x hw phone` runs.

  std::uint32_t width = 0;
  std::uint32_t height = 0;
  float density = 1.0F;
  bool paused = false;
  bool context_lost = false;

  std::uint64_t last_frame_ns = 0;
  std::uint64_t last_present_ns = 0; // When the last swap returned.
  double smoothed_fps = 60.0;
  spectrae::app::FramePacer pacer; // For the frame limit; a selftest runs without one.
  double overlay_stats_age = kOverlayStatsSeconds;
  double log_age = 0.0;
  std::uint64_t frames = 0;

  [[nodiscard]] spectrae::app::Session& session() const {
    return stack.session();
  }

  void release_gl() {
    if (selftest) {
      selftest->release_gl();
    }
    stack.stop();
    thumbnail_capturer.reset();
    frame_cost.reset();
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
        std::make_unique<shell::BackgroundImages>(shell::image_files_in(std::move(thumb_dirs)));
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
  app.preferences = std::make_unique<shell::PreferencesKeeper>(
      app.selftest ? std::filesystem::path{} : app.preferences_path);
  std::vector<std::filesystem::path> texture_dirs;
  if (!app.pack.textures_dir.empty()) {
    texture_dirs.push_back(app.pack.textures_dir);
  }
  if (!app.imported_dir.empty()) {
    texture_dirs.push_back(app.imported_dir / "textures");
  }
  app.transfers = std::make_unique<shell::VisualTransfers>(app.imported_dir, *app.preferences,
                                                           std::move(texture_dirs));
}

// settings.json next to preferences.json. Selftest runs never read or write it.
void load_settings(App& app) {
  std::unique_ptr<spectrae::ports::ISettingsStore> store;
  if (!app.selftest && !app.preferences_path.empty()) {
    store = std::make_unique<spectrae::adapters::settings_json::SettingsJsonStore>(
        app.preferences_path.parent_path() / "settings.json");
  }
  app.keeper = std::make_unique<shell::SettingsKeeper>(std::move(store));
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
  config.last_resort_id = shell::kSpectrumBarsId;
  // Dense screens (the SM-F966B main display is 4.3 MP) start below full scale, so the first
  // frames do not miss vsync before the governor steps down.
  config.governor.initial_scale = spectrae::app::initial_scale_for_output(app.width, app.height);
  return config;
}

std::filesystem::path stored_preferences(const App& app) {
  return app.selftest ? std::filesystem::path{} : app.preferences_path;
}

// What both kinds of stack start from. Selftest runs never read or write the user's files.
shell::EngineStackParts common_parts(App& app, std::uint64_t seed) {
  shell::EngineStackParts parts;
  parts.clock = &app.stack_clock.emplace();
  parts.audio = &app.demo_audio;
  parts.work = &app.engine_work;
  parts.director = director_config(app, seed);
  parts.settings = app.controller.settings();
  // On first run, the first preset waits until the warning is accepted.
  parts.pick_first = app.controller.state().screen != spectrae::ui::UiScreen::FirstRun;
  return parts;
}

shell::EngineStackParts native_parts(App& app, std::uint64_t seed) {
  shell::EngineStackParts parts = common_parts(app, seed);
  // The likes and hidden visuals of the same file, so a run without projectM keeps them.
  parts.repository = app.preferences->wrap(
      std::make_unique<spectrae::adapters::preset_manifest::CombinedPresetRepository>(
          nullptr, std::filesystem::path{}, stored_preferences(app),
          shell::native_builtin_presets()));
  parts.engine = std::make_unique<spectrae::adapters::engine_native::NativeShaderEngine>();
  return parts;
}

std::optional<shell::EngineStackParts> projectm_parts([[maybe_unused]] App& app,
                                                      [[maybe_unused]] std::uint64_t seed) {
#if SPECTRAE_ANDROID_HAS_PROJECTM
  if (!app.pack.ok) {
    SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                "spectrae: ProjectMEngine unavailable (no extracted pack)");
    return std::nullopt;
  }
  shell::EngineStackParts parts = common_parts(app, seed);
  const std::filesystem::path prefs = stored_preferences(app);
  auto manifest_repo =
      std::make_unique<spectrae::adapters::preset_manifest::PresetManifestRepository>(
          app.pack.manifest_path, prefs);
  std::unique_ptr<spectrae::ports::IPresetRepository> bundled =
      std::make_unique<shell::PathResolvingRepository>(std::move(manifest_repo), app.pack.pack_dir);
  parts.repository = app.preferences->wrap(
      std::make_unique<spectrae::adapters::preset_manifest::CombinedPresetRepository>(
          std::move(bundled), app.selftest ? std::filesystem::path{} : app.imported_dir, prefs,
          std::vector{shell::spectrum_bars_preset()}));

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
  parts.engine = std::make_unique<spectrae::adapters::engine_projectm::ProjectMEngine>(pm_config);
  parts.native = std::make_unique<spectrae::adapters::engine_native::NativeShaderEngine>();
  parts.on_preset_broken = shell::broken_visual_message(app.controller);
  return parts;
#else
  return std::nullopt;
#endif
}

std::optional<shell::EngineStackParts> stack_parts(App& app, EngineKind kind) {
  const std::uint64_t seed = app.selftest ? kSelftestSeed : random_seed();
  return kind == EngineKind::ProjectM ? projectm_parts(app, seed) : native_parts(app, seed);
}

void show_director(App& app, spectrae::app::Director* director) {
  app.controller.bind_director(director);
  if (director == nullptr) {
    return;
  }
  // GPU results still in flight measured the other engine.
  app.frame_cost->discard();
  if (app.stack.kind() == EngineKind::Native) {
    SDL_Log("spectrae: active engine NativeShaderEngine");
    return;
  }
  const spectrae::core::PresetMetadata* current = director->current_preset();
  SDL_Log("spectrae: active engine ProjectMEngine (pack=%s, preset=%s)", app.pack.version.c_str(),
          current != nullptr ? current->id.c_str() : "-");
}

void start_engine(App& app, EngineKind kind) {
  if (kind == EngineKind::ProjectM) {
    app.stack.start_projectm_or_native();
  } else {
    app.stack.start(kind);
  }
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

void handle_host_request(App& app, shell::HostRequest request) {
  switch (request) {
  case shell::HostRequest::RequestAudioPermission:
    call_activity_void("requestAudioPermission");
    break;
  case shell::HostRequest::StartDemoBeat:
    app.demo_audio.set_demo(true);
    // The microphone does not record behind the demo beat.
    if (AndroidAudioSource* source = g_audio.load(std::memory_order_acquire);
        source != nullptr && source->capture_mode() == AndroidCaptureMode::Microphone) {
      call_activity_void("useDevice");
    }
    refresh_audio_status(app);
    break;
  case shell::HostRequest::AllowAudioAccess:
    call_activity_void("allowAudioAccess");
    break;
  case shell::HostRequest::UseDevice:
    app.demo_audio.set_demo(false);
    call_activity_void("useDevice");
    refresh_audio_status(app);
    break;
  case shell::HostRequest::UseMicrophone:
    app.demo_audio.set_demo(false);
    call_activity_void("useMicrophone");
    refresh_audio_status(app);
    break;
  case shell::HostRequest::LeaveDemoBeat:
    app.demo_audio.set_demo(false);
    refresh_audio_status(app);
    break;
  case shell::HostRequest::ImportVisuals:
    call_activity_void("openImportPicker");
    break;
  case shell::HostRequest::ExportLiked:
    call_activity_void("openExportPicker");
    break;
  case shell::HostRequest::OpenSourceCode:
  case shell::HostRequest::OpenPrivacyPolicy:
    shell::open_about_page(app.controller, request, &SDL_OpenURL);
    break;
  case shell::HostRequest::None:
  case shell::HostRequest::Quit:
  case shell::HostRequest::ApplyFullscreen:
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
          engine_log_name(app.stack.shown_kind()),
          static_cast<unsigned long long>(stats.frames_rendered), app.smoothed_fps, app.width,
          app.height, static_cast<double>(stats.current_scale),
          preset != nullptr ? preset->id.c_str() : "-",
          app.controller.state().overlay_visible() ? 1 : 0,
          app.controller.state().audio_source_label.c_str(),
          app.controller.state().audio_status_banner.c_str(),
          static_cast<unsigned long long>(audio.pushed_frames),
          static_cast<unsigned long long>(audio.read_frames));
}

void tick_engine(App& app, const spectrae::ports::RenderTarget& target) {
  const spectrae::ports::RenderTarget output{target.framebuffer, app.width, app.height};
  // A selftest has to report a visual that fails, not play on without it.
  if (app.selftest) {
    app.session().tick(output, app.frame_cost->cost_ms());
  } else {
    app.stack.tick(output, app.frame_cost->cost_ms());
  }
}

void draw_overlay(App& app) {
  const auto start = std::chrono::steady_clock::now();
  const shell::GlOverlayRenderer::Stats before = app.overlay->stats();
  const std::uint64_t decoded_before = app.thumbnails ? app.thumbnails->decoded() : 0U;
  app.overlay->set_frame({0, app.width, app.height}, app.controller.revision());
  app.overlay->render_overlay(app.controller.state(), app.controller.layout());
  const shell::GlOverlayRenderer::Stats& after = app.overlay->stats();
  android::FrameWork& work = app.frame_work;
  work.upload_ms = after.image_upload_ms - before.image_upload_ms;
  work.overlay_ms = shell::elapsed_ms(start) - work.upload_ms;
  work.image_uploads = after.image_uploads - before.image_uploads;
  work.images_decoded = app.thumbnails ? app.thumbnails->decoded() - decoded_before : 0U;
  if (after.atlas_overflows > before.atlas_overflows) {
    SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                "spectrae: overlay glyph atlas full; some glyphs or icons were dropped");
  }
}

// Everything that needs only the context and the viewport; the engines come after it.
void create_gl_objects(App& app) {
  app.overlay = std::make_unique<shell::GlOverlayRenderer>(app.thumbnails.get());
  app.frame_cost = std::make_unique<shell::FrameCostMeter>();
  if (!app.selftest && !app.imported_dir.empty()) {
    app.thumbnail_capturer = std::make_unique<shell::ThumbnailCapturer>(app.imported_dir);
  }
  app.internal =
      std::make_unique<spectrae::adapters::render_gl::OffscreenFramebuffer>(app.width, app.height);
}

// Android may take the GL context away while the app is in the background. SDL has made a new one
// current by now, and every GL object of the old one is gone.
void rebuild_after_lost_context(App& app) {
  SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "spectrae: GL context lost, rebuilding");
  const EngineKind engine = app.stack.kind();
  std::string saved_preset_id;
  if (const spectrae::core::PresetMetadata* current = app.session().director().current_preset()) {
    saved_preset_id = current->id;
  }
  const bool saved_locked = app.session().director().is_locked();
  app.release_gl();
  while (glGetError() != GL_NO_ERROR) { // Deleting a program the new context does not know.
  }
  app.gl = SDL_GL_GetCurrentContext();
  create_gl_objects(app);
  start_engine(app, engine);
  if (app.stack.kind() == engine) {
    spectrae::app::Director& director = app.session().director();
    const bool restored = !saved_preset_id.empty() && director.select_preset(saved_preset_id);
    if (saved_locked && (restored || saved_preset_id.empty()) && !director.is_locked()) {
      director.toggle_lock();
    }
  }
}

// One engine frame on the swapchain, measured for the governor, with the overlay on top.
void render_visual(App& app, double dt) {
  app.frame_cost->begin_frame();
  const float scale_before = app.session().director().latest_resolution().scale;
  const std::uint64_t switches_before = app.stack.engine_switches();
  const spectrae::ports::RenderTarget target = app.internal->target();
  const std::uint64_t tick_start = SDL_GetTicksNS();
  tick_engine(app, target);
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
  shell::GlCompositor::blit(target.framebuffer, dims.width, dims.height, 0, app.width, app.height);
  if (app.selftest) {
    const auto start = std::chrono::steady_clock::now();
    if (app.selftest->sample(app.width, app.height)) {
      app.frame_work.probe_ms = shell::elapsed_ms(start);
    }
  }
  if (app.controller.state().has_content()) {
    draw_overlay(app);
  }
  app.frame_cost->end_frame(tick_ms, app.controller.settings().frame_limit_fps != 0);
  if (app.stack.engine_switches() != switches_before ||
      app.session().director().latest_resolution().scale != scale_before) {
    app.frame_cost->discard();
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
  const shell::EngineWork engine_before = app.engine_work;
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
        shell::elapsed_ms(input_start) - (app.engine_work.load_ms - load_ms_before);
  }

  const std::uint64_t now = SDL_GetTicksNS();
  double dt = static_cast<double>(now - app.last_frame_ns) * 1e-9;
  app.last_frame_ns = now;
  if (dt > kMaxFrameSeconds) {
    dt = 0.0;
  }
  app.smoothed_fps = shell::smoothed_fps(app.smoothed_fps, dt);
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
    for (const shell::HostRequest request : g_accessibility.apply_actions(app.controller)) {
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
    app.frame_cost->discard();
    draw_overlay(app);
  } else {
    render_visual(app, dt);
  }
  app.frame_work.cpu_ms = shell::elapsed_ms(frame_start);
  const auto swap_start = std::chrono::steady_clock::now();
  if (!SDL_GL_SwapWindow(app.window)) {
    SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "spectrae: SDL_GL_SwapWindow: %s", SDL_GetError());
  }
  app.frame_work.swap_ms = shell::elapsed_ms(swap_start);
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
    work.engine_switches = app.stack.engine_switches();
    work.scale = static_cast<double>(app.session().director().latest_resolution().scale);
    const SDL_DisplayMode* mode = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(app.window));
    const bool quit = app.selftest->end_frame(
        {.director = app.session().director(),
         .audio = g_audio.load(std::memory_order_acquire),
         .engine = shell::engine_kind_name(app.stack.shown_kind()),
         .engine_switches = app.stack.engine_switches(),
         .interval_seconds = interval,
         .render_ms = app.frame_cost->cost_ms(),
         .presets_loaded = app.stack.presets_loaded(),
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
    SDL_Log("spectrae: GPU frame timer %s", app->frame_cost->measures_gpu()
                                                ? "on (GL_EXT_disjoint_timer_query)"
                                                : "off (CPU only)");
    app->audio.selftest = app->selftest ? &app->selftest->test() : nullptr;
    app->controller.set_input_mode(app->television ? spectrae::ui::InputMode::DPad
                                                   : spectrae::ui::InputMode::Touch);
    // docs/ui/spec.md lists no microphone on a TV.
    app->controller.set_microphone_supported(!app->television &&
                                             call_activity_bool("hasMicrophone"));
    with_activity([&app](JNIEnv* env, jobject activity) {
      app->controller.set_media_control(&app->media.emplace(env, activity));
    });
    app->controller.set_language(shell::system_language());
    load_settings(*app);
    app->controller.set_app_info(shell::load_app_info(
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
      start_engine(*app, EngineKind::Native);
    } else if (selftest_engine == "projectm") {
      if (!app->stack.try_start_projectm()) {
        throw std::runtime_error("ProjectMEngine unavailable for --engine projectm");
      }
    } else {
      start_engine(*app, EngineKind::ProjectM);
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
  shell::HostRequest request = shell::HostRequest::None;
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
    app.frame_cost->discard();
    break;
  case SDL_EVENT_LOCALE_CHANGED:
    app.controller.set_language(shell::system_language());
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
      request = app.controller.handle_key(shell::Key::Escape);
    }
    break;
  default:
    break;
  }
  handle_host_request(app, request);
  return request == shell::HostRequest::Quit ? SDL_APP_SUCCESS : SDL_APP_CONTINUE;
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
  const bool has_stack = app != nullptr && app->stack.running();
  if (chosen.export_fd.get() >= 0 && !has_stack) {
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
  if (chosen.export_fd.get() >= 0 && has_stack) {
    app->transfers->export_to_fd(std::move(chosen.export_fd),
                                 app->session().director().catalog().presets());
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
