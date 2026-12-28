#pragma once

#include "app/session.hpp"
#include "core/user_settings.hpp"
#include "hosts/desktop/background_images.hpp"
#include "hosts/desktop/desktop_cli.hpp"
#include "hosts/desktop/engine_switch.hpp"
#include "hosts/desktop/preferences_keeper.hpp"
#include "hosts/desktop/user_data.hpp"
#include "ports/i_audio_source.hpp"
#include "ports/i_clock.hpp"
#include "ports/i_preset_repository.hpp"
#include "ports/i_settings_store.hpp"
#include "ports/i_visualizer_engine.hpp"
#include "ui/i_image_provider.hpp"
#include "ui/ui_state.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace spectrae::hosts::desktop {

enum class EngineKind : std::uint8_t {
  None, // No GL engine; the host shows a frozen test pattern behind the overlay.
  Native,
  ProjectM, // With Spectrum bars next to the MilkDrop presets.
};

[[nodiscard]] bool engine_built(EngineKind kind);
[[nodiscard]] std::string_view engine_kind_name(EngineKind kind);
// Auto picks projectM, then the native engine, then None. Returns nullopt (and sets `error`) when
// the requested engine is not built.
[[nodiscard]] std::optional<EngineKind> resolve_engine(EngineChoice choice, std::string& error);
// One visualizer stack. Build and destroy it with the GL context current: engines own GL objects.
// Members are declared so the session goes first, then the engine, then the presets.
struct Pipeline {
  EngineKind kind = EngineKind::None;
  std::unique_ptr<ports::IPresetRepository> repository;
  std::unique_ptr<ports::IVisualizerEngine> engine;
  std::unique_ptr<app::Session> session;
  EngineSwitch* engine_switch = nullptr; // `engine` when `kind` is ProjectM, else null.

  // The engine drawing now, and how often it changed.
  [[nodiscard]] EngineKind shown_kind() const {
    return engine_switch != nullptr && engine_switch->native_shown() ? EngineKind::Native : kind;
  }
  [[nodiscard]] std::uint64_t engine_switches() const {
    return engine_switch != nullptr ? engine_switch->switches() : 0U;
  }
};

// Resolves writable paths once and copies legacy data before anything opens those paths.
[[nodiscard]] UserDataPaths resolve_user_data(const DesktopCliOptions& options);

[[nodiscard]] std::unique_ptr<ports::ISettingsStore> make_settings_store(const UserDataPaths& data);

// The version and license texts for About: from licenses/ next to the executable (releases, and the
// Windows build), else from the source tree.
[[nodiscard]] std::shared_ptr<const ui::AppInfo> make_app_info();

// The thumbnails of the preset pack and imported visuals, or null without either.
[[nodiscard]] std::unique_ptr<BackgroundImages> make_thumbnails(const DesktopCliOptions& options,
                                                                const UserDataPaths& data);

// Directories searched for textures referenced by presets (bundled and imported).
[[nodiscard]] std::vector<std::filesystem::path>
resolve_texture_dirs(const DesktopCliOptions& options, const UserDataPaths& data);

// Likes and hidden visuals are saved through `preferences`, which must outlive the pipeline. Throws
// std::runtime_error when the engine cannot be created.
[[nodiscard]] std::unique_ptr<Pipeline>
make_pipeline(EngineKind kind, const DesktopCliOptions& options, const UserDataPaths& data,
              ports::IClock& clock, ports::IAudioSource* audio, std::uint64_t seed,
              const core::UserSettings& settings = {}, PreferencesKeeper* preferences = nullptr);

struct AudioSetup {
  std::unique_ptr<ports::IAudioSource> source;
  std::string id;     // "pulse", "synthetic", or "wav:<file name>" for reports.
  std::string label;  // Overlay text.
  std::string banner; // Overlay warning, e.g. when live capture fell back to synthetic audio.
  std::string error;  // Set when the requested source cannot be opened at all.
};

[[nodiscard]] AudioSetup make_audio(const DesktopCliOptions& options);

} // namespace spectrae::hosts::desktop
