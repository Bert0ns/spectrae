#pragma once

#include "app/session.hpp"
#include "core/user_settings.hpp"
#include "hosts/desktop/desktop_cli.hpp"
#include "hosts/desktop/desktop_controller.hpp"
#include "ports/i_audio_source.hpp"
#include "ports/i_clock.hpp"
#include "ports/i_preset_repository.hpp"
#include "ports/i_settings_store.hpp"
#include "ports/i_visualizer_engine.hpp"
#include "ui/i_image_provider.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace spectrae::hosts::desktop {

enum class EngineKind : std::uint8_t {
  None, // No GL engine; the host shows a frozen test pattern behind the overlay.
  Native,
  ProjectM,
};

[[nodiscard]] bool engine_built(EngineKind kind);
[[nodiscard]] std::string_view engine_kind_name(EngineKind kind);
// Auto picks projectM, then the native engine, then None. Returns nullopt (and sets `error`) when
// the requested engine is not built.
[[nodiscard]] std::optional<EngineKind> resolve_engine(EngineChoice choice, std::string& error);
// The other GL engine when both are built, otherwise `current`.
[[nodiscard]] EngineKind other_engine(EngineKind current);

// One visualizer stack. Build and destroy it with the GL context current: engines own GL objects.
// Members are declared so the session goes first, then the engine, then the presets.
struct Pipeline {
  EngineKind kind = EngineKind::None;
  std::unique_ptr<ports::IPresetRepository> repository;
  std::unique_ptr<ports::IVisualizerEngine> engine;
  std::unique_ptr<app::Session> session;
};

// The settings file beside preferences.json, or null when the presets have no manifest (the
// fixtures of a source build), where likes are not stored either.
[[nodiscard]] std::unique_ptr<ports::ISettingsStore>
make_settings_store(const DesktopCliOptions& options);

// The thumbnails of the preset pack, or null without one.
[[nodiscard]] std::unique_ptr<ui::IImageProvider> make_thumbnails(const DesktopCliOptions& options);

// Throws std::runtime_error when the engine cannot be created.
[[nodiscard]] std::unique_ptr<Pipeline>
make_pipeline(EngineKind kind, const DesktopCliOptions& options, ports::IClock& clock,
              ports::IAudioSource* audio, std::uint64_t seed,
              const core::UserSettings& settings = {});

[[nodiscard]] core::VisualStyle engine_style(EngineKind kind);

// Makes `pipeline` the one the controller shows.
void bind_pipeline(DesktopController& controller, Pipeline& pipeline);

struct AudioSetup {
  std::unique_ptr<ports::IAudioSource> source;
  std::string id;     // "pulse", "synthetic", or "wav:<file name>" for reports.
  std::string label;  // Overlay text.
  std::string banner; // Overlay warning, e.g. when live capture fell back to synthetic audio.
  std::string error;  // Set when the requested source cannot be opened at all.
};

[[nodiscard]] AudioSetup make_audio(const DesktopCliOptions& options);

} // namespace spectrae::hosts::desktop
