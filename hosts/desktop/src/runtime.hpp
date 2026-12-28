#pragma once

#include "app/session.hpp"
#include "core/user_settings.hpp"
#include "hosts/desktop/background_images.hpp"
#include "hosts/desktop/desktop_cli.hpp"
#include "hosts/desktop/engine_switch.hpp"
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

// The settings file beside preferences.json, or null when nothing is stored (a source build playing
// the fixtures).
[[nodiscard]] std::unique_ptr<ports::ISettingsStore>
make_settings_store(const DesktopCliOptions& options);

// Earlier releases kept the user's data next to the executable: copies it to the user's folder,
// when this run stores there. Call it before anything reads or writes that folder.
void adopt_packaged_data(const DesktopCliOptions& options);

// The version and license texts for About: from licenses/ next to the executable (releases, and the
// Windows build), else from the source tree.
[[nodiscard]] std::shared_ptr<const ui::AppInfo> make_app_info();

// The thumbnails of the preset pack and imported visuals, or null without either.
[[nodiscard]] std::unique_ptr<BackgroundImages> make_thumbnails(const DesktopCliOptions& options);

// Directory storing user-imported presets, textures, and thumbnails (separate from bundled packs).
[[nodiscard]] std::filesystem::path resolve_imported_dir(const DesktopCliOptions& options);

// Directories searched for textures referenced by presets (bundled and imported).
[[nodiscard]] std::vector<std::filesystem::path>
resolve_texture_dirs(const DesktopCliOptions& options);

// Throws std::runtime_error when the engine cannot be created.
[[nodiscard]] std::unique_ptr<Pipeline>
make_pipeline(EngineKind kind, const DesktopCliOptions& options, ports::IClock& clock,
              ports::IAudioSource* audio, std::uint64_t seed,
              const core::UserSettings& settings = {});

struct AudioSetup {
  std::unique_ptr<ports::IAudioSource> source;
  std::string id;     // "pulse", "synthetic", or "wav:<file name>" for reports.
  std::string label;  // Overlay text.
  std::string banner; // Overlay warning, e.g. when live capture fell back to synthetic audio.
  std::string error;  // Set when the requested source cannot be opened at all.
};

[[nodiscard]] AudioSetup make_audio(const DesktopCliOptions& options);

} // namespace spectrae::hosts::desktop
