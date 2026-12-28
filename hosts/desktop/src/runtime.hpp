#pragma once

#include "core/user_settings.hpp"
#include "hosts/desktop/desktop_cli.hpp"
#include "hosts/desktop/user_data.hpp"
#include "ports/i_audio_source.hpp"
#include "ports/i_clock.hpp"
#include "ports/i_settings_store.hpp"
#include "shell/background_images.hpp"
#include "shell/engine_stack.hpp"
#include "shell/preferences_keeper.hpp"
#include "ui/i_image_provider.hpp"
#include "ui/ui_state.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace spectrae::hosts::desktop {

using shell::EngineKind;

[[nodiscard]] bool engine_built(EngineKind kind);
// Auto picks projectM, then the native engine, then None. Returns nullopt (and sets `error`) when
// the requested engine is not built.
[[nodiscard]] std::optional<EngineKind> resolve_engine(EngineChoice choice, std::string& error);

// Resolves writable paths once and copies legacy data before anything opens those paths.
[[nodiscard]] UserDataPaths resolve_user_data(const DesktopCliOptions& options);

[[nodiscard]] std::unique_ptr<ports::ISettingsStore> make_settings_store(const UserDataPaths& data);

// The version and license texts for About: from licenses/ next to the executable (releases, and the
// Windows build), else from the source tree.
[[nodiscard]] std::shared_ptr<const ui::AppInfo> make_app_info();

// The thumbnails of the preset pack and imported visuals, or null without either.
[[nodiscard]] std::unique_ptr<shell::BackgroundImages>
make_thumbnails(const DesktopCliOptions& options, const UserDataPaths& data);

// Directories searched for textures referenced by presets (bundled and imported).
[[nodiscard]] std::vector<std::filesystem::path>
resolve_texture_dirs(const DesktopCliOptions& options, const UserDataPaths& data);

// What shell::EngineStack builds a stack of `kind` from. Likes and hidden visuals are saved through
// `preferences`. Throws std::runtime_error when the engine cannot be created.
[[nodiscard]] shell::EngineStackParts
make_stack_parts(EngineKind kind, const DesktopCliOptions& options, const UserDataPaths& data,
                 ports::IClock& clock, ports::IAudioSource* audio, std::uint64_t seed,
                 const core::UserSettings& settings = {},
                 shell::PreferencesKeeper* preferences = nullptr);

struct AudioSetup {
  std::unique_ptr<ports::IAudioSource> source;
  std::string id;     // "pulse", "synthetic", or "wav:<file name>" for reports.
  std::string label;  // Overlay text.
  std::string banner; // Overlay warning, e.g. when live capture fell back to synthetic audio.
  std::string error;  // Set when the requested source cannot be opened at all.
};

[[nodiscard]] AudioSetup make_audio(const DesktopCliOptions& options);

} // namespace spectrae::hosts::desktop
