#include "runtime.hpp"

#include "adapters/preset_manifest/combined_preset_repository.hpp"
#include "adapters/preset_manifest/preset_manifest_repository.hpp"
#include "adapters/settings_json/settings_json_store.hpp"
#include "hosts/desktop/app_info.hpp"
#include "hosts/desktop/background_images.hpp"
#include "hosts/desktop/host_support.hpp"
#include "hosts/desktop/settings_keeper.hpp"
#include "hosts/desktop/user_data.hpp"

#if SPECTRAE_DESKTOP_HAS_GL
#include "adapters/engine_native/native_shader_engine.hpp"
#endif
#if SPECTRAE_DESKTOP_HAS_PROJECTM
#include "adapters/engine_projectm/projectm_engine.hpp"
#endif
#if SPECTRAE_DESKTOP_HAS_PULSE
#include "adapters/audio_pulse/pulse_audio_source.hpp"
#endif
#if SPECTRAE_DESKTOP_HAS_WASAPI
#include "adapters/audio_wasapi/wasapi_audio_source.hpp"
#endif

#include <SDL3/SDL_filesystem.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <utility>

namespace spectrae::hosts::desktop {
namespace {

constexpr double kSyntheticClipSeconds = 8.0;

std::string upper(std::string_view text) {
  std::string out(text);
  std::transform(out.begin(), out.end(), out.begin(),
                 [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
  return out;
}

std::filesystem::path fixture_presets_dir() {
  const std::filesystem::path local = "fixtures/presets";
  std::error_code ec;
  if (std::filesystem::is_directory(local, ec)) {
    return local;
  }
  return std::filesystem::path(SPECTRAE_DESKTOP_SOURCE_DIR) / "fixtures" / "presets";
}

// Empty when unknown.
std::filesystem::path executable_dir() {
  const char* base = SDL_GetBasePath(); // UTF-8
  return base == nullptr
             ? std::filesystem::path{}
             : std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(base)));
}

// The pack a release archive ships next to the executable.
std::optional<std::filesystem::path> packaged_manifest() {
  return bundled_manifest(executable_dir());
}

std::filesystem::path manifest_dir_of(const std::filesystem::path& manifest) {
  return manifest.has_parent_path() ? manifest.parent_path() : std::filesystem::path(".");
}

std::optional<std::filesystem::path> active_manifest(const DesktopCliOptions& options) {
  return options.manifest ? options.manifest : packaged_manifest();
}

// The user's data folder when this run stores there, else empty. Empty too when SDL cannot name it,
// which leaves the data beside the manifest. SDL creates the folder, hence the check first.
std::filesystem::path user_dir(const DesktopCliOptions& options) {
  if (!uses_user_folder(options, packaged_manifest().has_value())) {
    return {};
  }
  char* pref = SDL_GetPrefPath("Spectrae", "Spectrae"); // UTF-8
  if (pref == nullptr) {
    return {};
  }
  const std::filesystem::path dir(std::u8string(reinterpret_cast<const char8_t*>(pref)));
  SDL_free(pref);
  return dir;
}

UserDataPaths data_paths(const DesktopCliOptions& options) {
  return user_data_paths(options, active_manifest(options), user_dir(options));
}

std::unique_ptr<ports::IPresetRepository>
make_repository(EngineKind kind, const DesktopCliOptions& options,
                const std::optional<std::filesystem::path>& manifest) {
  if (kind != EngineKind::ProjectM) {
    if (options.manifest) {
      std::cerr << "spectrae_desktop: --manifest lists MilkDrop presets; the "
                << engine_kind_name(kind) << " engine plays its built-in presets\n";
    }
    // The likes and hidden visuals of the same file as with projectM.
    std::filesystem::path stored;
    if (kind == EngineKind::Native && !options.selftest) {
      stored = data_paths(options).preferences;
    }
    return std::make_unique<adapters::preset_manifest::CombinedPresetRepository>(
        nullptr, std::filesystem::path{}, stored, native_builtin_presets());
  }
  std::unique_ptr<ports::IPresetRepository> bundled;
  const UserDataPaths data = data_paths(options);
  if (!manifest) {
    bundled = std::make_unique<BuiltinPresetRepository>(milk_presets_in(fixture_presets_dir()));
  } else {
    const std::filesystem::path manifest_dir = manifest_dir_of(*manifest);
    bundled = std::make_unique<PathResolvingRepository>(
        std::make_unique<adapters::preset_manifest::PresetManifestRepository>(*manifest,
                                                                              data.preferences),
        options.presets_dir.value_or(manifest_dir));
  }
  std::filesystem::path imported_dir = data.imported_dir;
  if (options.selftest && options.import_paths.empty()) {
    imported_dir.clear();
  }
  return std::make_unique<adapters::preset_manifest::CombinedPresetRepository>(
      std::move(bundled), imported_dir, data.preferences, std::vector{spectrum_bars_preset()});
}

std::unique_ptr<ports::IVisualizerEngine>
make_engine(EngineKind kind, [[maybe_unused]] const DesktopCliOptions& options,
            [[maybe_unused]] const std::optional<std::filesystem::path>& manifest) {
  switch (kind) {
  case EngineKind::None:
    return nullptr;
  case EngineKind::Native:
#if SPECTRAE_DESKTOP_HAS_GL
    return std::make_unique<adapters::engine_native::NativeShaderEngine>();
#else
    break;
#endif
  case EngineKind::ProjectM:
#if SPECTRAE_DESKTOP_HAS_PROJECTM
  {
    adapters::engine_projectm::ProjectMConfig config;
    if (manifest) {
      const std::filesystem::path textures =
          options.presets_dir.value_or(manifest_dir_of(*manifest)) / "textures";
      std::error_code ec;
      if (std::filesystem::is_directory(textures, ec)) {
        config.texture_search_paths.push_back(textures.string());
      }
    }
    const std::filesystem::path imported_dir = data_paths(options).imported_dir;
    if (!imported_dir.empty()) {
      config.texture_search_paths.push_back((imported_dir / "textures").string());
    }
    return std::make_unique<adapters::engine_projectm::ProjectMEngine>(std::move(config));
  }
#else
    break;
#endif
  }
  throw std::runtime_error("engine not built: " + std::string(engine_kind_name(kind)));
}

std::unique_ptr<ports::IAudioSource> synthetic_source() {
  return std::make_unique<LoopingAudioSource>(std::make_unique<ports::MemoryAudioSource>(
      make_synthetic_audio(kSyntheticClipSeconds), "synthetic"));
}

} // namespace

bool engine_built(EngineKind kind) {
  switch (kind) {
  case EngineKind::None:
    return true;
  case EngineKind::Native:
    return SPECTRAE_DESKTOP_HAS_GL != 0;
  case EngineKind::ProjectM:
    return SPECTRAE_DESKTOP_HAS_PROJECTM != 0;
  }
  return false;
}

std::string_view engine_kind_name(EngineKind kind) {
  switch (kind) {
  case EngineKind::None:
    return "none";
  case EngineKind::Native:
    return "native";
  case EngineKind::ProjectM:
    return "projectm";
  }
  return "none";
}

std::optional<EngineKind> resolve_engine(EngineChoice choice, std::string& error) {
  switch (choice) {
  case EngineChoice::Auto:
    if (engine_built(EngineKind::ProjectM)) {
      return EngineKind::ProjectM;
    }
    return engine_built(EngineKind::Native) ? EngineKind::Native : EngineKind::None;
  case EngineChoice::None:
    return EngineKind::None;
  case EngineChoice::Native:
    if (engine_built(EngineKind::Native)) {
      return EngineKind::Native;
    }
    error = "built without OpenGL (SPECTRAE_ENABLE_HEADLESS_EGL, or SPECTRAE_ENABLE_DESKTOP_GL on "
            "Windows)";
    return std::nullopt;
  case EngineChoice::ProjectM:
    if (engine_built(EngineKind::ProjectM)) {
      return EngineKind::ProjectM;
    }
    error = "built without libprojectM (SPECTRAE_ENABLE_PROJECTM)";
    return std::nullopt;
  }
  return std::nullopt;
}

std::unique_ptr<ports::ISettingsStore> make_settings_store(const DesktopCliOptions& options) {
  const std::filesystem::path path = data_paths(options).settings;
  if (path.empty()) {
    return nullptr;
  }
  return std::make_unique<adapters::settings_json::SettingsJsonStore>(path);
}

void adopt_packaged_data(const DesktopCliOptions& options) {
  const std::filesystem::path to = user_dir(options);
  if (to.empty()) {
    return;
  }
  const std::filesystem::path from = manifest_dir_of(*packaged_manifest());
  for (const std::string& name : copy_user_data(from, to)) {
    std::cerr << "spectrae_desktop: could not copy " << name << " to the user data folder\n";
  }
}

std::filesystem::path resolve_imported_dir(const DesktopCliOptions& options) {
  return data_paths(options).imported_dir;
}

std::vector<std::filesystem::path> resolve_texture_dirs(const DesktopCliOptions& options) {
  std::vector<std::filesystem::path> dirs;
  const std::optional<std::filesystem::path> manifest = active_manifest(options);
  if (manifest) {
    dirs.push_back(options.presets_dir.value_or(manifest_dir_of(*manifest)) / "textures");
  }
  const std::filesystem::path imported = data_paths(options).imported_dir;
  if (!imported.empty()) {
    dirs.push_back(imported / "textures");
  }
  return dirs;
}

std::shared_ptr<const ui::AppInfo> make_app_info() {
  const std::filesystem::path packaged = executable_dir() / "licenses";
  // For a build from source: the desktop notice is generated only when the app is packaged.
  const std::filesystem::path source = std::filesystem::path(SPECTRAE_DESKTOP_SOURCE_DIR) /
                                       "hosts" / "android" / "app" / "src" / "main" / "assets" /
                                       "licenses";
  return load_app_info([&](std::string_view name) -> std::optional<std::string> {
    for (const std::filesystem::path& dir : {packaged, source}) {
      if (std::ifstream file(dir / name, std::ios::binary); file) {
        return std::string(std::istreambuf_iterator<char>(file), {});
      }
    }
    return std::nullopt;
  });
}

std::unique_ptr<BackgroundImages> make_thumbnails(const DesktopCliOptions& options) {
  const std::optional<std::filesystem::path> manifest = active_manifest(options);
  std::vector<std::filesystem::path> dirs;
  const std::filesystem::path imported = data_paths(options).imported_dir;
  if (!imported.empty()) {
    dirs.push_back(imported);
  }
  if (manifest) {
    dirs.push_back(options.presets_dir.value_or(manifest_dir_of(*manifest)));
  }
  if (dirs.empty()) {
    return nullptr;
  }
  return std::make_unique<BackgroundImages>(image_files_in(std::move(dirs)));
}

std::unique_ptr<Pipeline> make_pipeline(EngineKind kind, const DesktopCliOptions& options,
                                        ports::IClock& clock, ports::IAudioSource* audio,
                                        std::uint64_t seed, const core::UserSettings& settings) {
  auto pipeline = std::make_unique<Pipeline>();
  pipeline->kind = kind;
  std::optional<std::filesystem::path> manifest = options.manifest;
  if (!manifest && kind == EngineKind::ProjectM) {
    manifest = packaged_manifest();
    if (manifest) {
      std::cerr << "spectrae_desktop: playing the bundled preset pack\n";
    }
  }
  pipeline->repository = make_repository(kind, options, manifest);
  pipeline->engine = make_engine(kind, options, manifest);
  if (kind == EngineKind::ProjectM) {
    auto both = std::make_unique<EngineSwitch>(std::move(pipeline->engine),
                                               make_engine(EngineKind::Native, options, manifest));
    pipeline->engine_switch = both.get();
    pipeline->engine = std::move(both);
  }
  app::DirectorConfig config;
  config.seed = seed;
  config.last_resort_id = kSpectrumBarsId;
  pipeline->session = std::make_unique<app::Session>(
      clock, audio, pipeline->engine.get(), pipeline->repository.get(), nullptr, nullptr, config);
  pipeline->session->start();
  apply_settings(pipeline->session->director(), settings);
  return pipeline;
}

AudioSetup make_audio(const DesktopCliOptions& options) {
  AudioSetup setup;
  std::string spec = options.audio;
  if (spec.empty()) {
    spec = options.selftest ? "synthetic" : "live";
  }

  // Live capture of what the machine is playing: PulseAudio/PipeWire monitor on Linux, WASAPI
  // loopback on Windows. "pulse" is accepted as an alias.
  if (spec == "live" || spec == "pulse") {
    std::string error = "no live capture backend on this platform";
#if SPECTRAE_DESKTOP_HAS_PULSE
    adapters::audio_pulse::PulseOpenResult live =
        adapters::audio_pulse::PulseAudioSource::create_live();
    if (live) {
      setup.source = std::move(live.source);
      setup.id = "pulse";
      setup.label = "AUDIO: PULSE MONITOR";
      return setup;
    }
    error = live.error;
#elif SPECTRAE_DESKTOP_HAS_WASAPI
    adapters::audio_wasapi::WasapiOpenResult live =
        adapters::audio_wasapi::WasapiAudioSource::create_live();
    if (live) {
      setup.source = std::move(live.source);
      setup.id = "wasapi";
      setup.label = "AUDIO: WASAPI LOOPBACK";
      return setup;
    }
    error = live.error;
#endif
    std::cerr << "spectrae_desktop: live capture unavailable (" << error
              << "); using synthetic audio\n";
    setup.banner = "NO LIVE AUDIO - PLAYING TEST SIGNAL";
    spec = "synthetic";
  }

  if (spec == "synthetic") {
    setup.source = synthetic_source();
    setup.id = "synthetic";
    setup.label = "AUDIO: SYNTHETIC";
    return setup;
  }

  std::optional<ports::WavFileSource> wav = ports::WavFileSource::open(spec);
  if (!wav) {
    setup.error = "cannot read WAV file: " + spec;
    return setup;
  }
  const std::string name = std::filesystem::path(spec).filename().string();
  setup.source =
      std::make_unique<LoopingAudioSource>(std::make_unique<ports::WavFileSource>(std::move(*wav)));
  setup.id = "wav:" + name;
  setup.label = "AUDIO: " + upper(name);
  return setup;
}

} // namespace spectrae::hosts::desktop
