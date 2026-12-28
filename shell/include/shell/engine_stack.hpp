#pragma once

#include "app/director.hpp"
#include "app/session.hpp"
#include "core/preset_catalog.hpp"
#include "core/user_settings.hpp"
#include "ports/i_audio_source.hpp"
#include "ports/i_clock.hpp"
#include "ports/i_preset_repository.hpp"
#include "ports/i_visualizer_engine.hpp"
#include "shell/engine_switch.hpp"
#include "shell/host_support.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace spectrae::shell {

class Controller;

// What a stack is built on.
enum class EngineKind : std::uint8_t {
  None,     // No GL engine; the desktop host shows a frozen test pattern behind the overlay.
  Native,   // Only the app's own visuals.
  ProjectM, // With Spectrum bars next to the MilkDrop presets.
};

// As in the selftest reports: "none", "native", or "projectm".
[[nodiscard]] std::string_view engine_kind_name(EngineKind kind);

// What a host puts into a stack. The pointers must outlive it.
struct EngineStackParts {
  ports::IClock* clock = nullptr; // Never null.
  ports::IAudioSource* audio = nullptr;
  std::unique_ptr<ports::IPresetRepository> repository;
  std::unique_ptr<ports::IVisualizerEngine> engine; // Null for EngineKind::None.
  // Plays the app's own visuals next to projectM; null for the other kinds. Build it after
  // `engine`.
  std::unique_ptr<ports::IVisualizerEngine> native;
  EngineWork* work = nullptr; // Times the engines when set.
  app::DirectorConfig director;
  core::UserSettings settings;
  std::function<void(const core::PresetMetadata&)> on_preset_broken;
  // Loads a visual at once, and a stack that has none to play counts as failed. Otherwise the first
  // frame picks one.
  bool pick_first = false;
};

// Tells the user which visual could not be loaded. `controller` must outlive the result.
[[nodiscard]] std::function<void(const core::PresetMetadata&)>
broken_visual_message(Controller& controller);

// The visualizer stack of a host: presets, engine, and session, at most one of each at a time. It
// falls back from projectM to the native engine and counts across the stacks it freed. Engines own
// GL objects, so use and destroy it on the render thread with the GL context current.
class EngineStack {
public:
  // Creates the adapters of `kind`, which only a host may name. Every earlier stack, a failed one
  // too, is gone by then. It throws when that fails, or logs why and returns nullopt.
  using Build = std::function<std::optional<EngineStackParts>(EngineKind kind)>;

  struct Hooks {
    // Gets the new stack's director once it runs, and null before a stack is freed. The destructor
    // does not call it.
    std::function<void(app::Director* director)> on_director;
    void (*log_warning)(const std::string& text) = [](const std::string& /*text*/) {};
    std::string native_name = "the native engine"; // For the log.
  };

  explicit EngineStack(Build build) : EngineStack(std::move(build), Hooks{}) {}
  EngineStack(Build build, Hooks hooks) : build_(std::move(build)), hooks_(std::move(hooks)) {}

  // Replaces the running stack, if any. Throws when the new one cannot be built or has nothing to
  // play; none runs then.
  void start(EngineKind kind);
  // Starts projectM. Logs why and returns false when that fails; none runs then.
  bool try_start_projectm();
  // Starts projectM, or else the native engine. Throws when both fail.
  void start_projectm_or_native();
  // Frees the running stack, if any.
  void stop();

  // Session::tick(), with tick_with_recovery() for projectM. When that does not help, the native
  // engine replaces projectM until the next start. Throws when the native engine fails.
  void tick(const ports::RenderTarget& target, double frame_cost_ms);

  [[nodiscard]] bool running() const {
    return stack_ != nullptr;
  }

  // Only while a stack runs.
  [[nodiscard]] app::Session& session() const {
    return *stack_->session;
  }
  [[nodiscard]] ports::IVisualizerEngine& engine() const { // Not for EngineKind::None.
    return *stack_->engine;
  }
  [[nodiscard]] EngineKind kind() const {
    return stack_->kind;
  }
  // The engine drawing now: Native for one of the app's own visuals, on projectM's stack too.
  [[nodiscard]] EngineKind shown_kind() const;

  // Of every stack so far.
  [[nodiscard]] std::uint64_t presets_loaded() const;
  // How often the engine on screen changed, a fallback while rendering included.
  [[nodiscard]] std::uint64_t engine_switches() const;

private:
  // Members are declared so the session goes first, then the engine, then the presets.
  struct Stack {
    EngineKind kind = EngineKind::None;
    std::unique_ptr<ports::IPresetRepository> repository;
    std::unique_ptr<ports::IVisualizerEngine> engine;
    std::unique_ptr<app::Session> session;
    EngineSwitch* engine_switch = nullptr; // Inside `engine` when `kind` is ProjectM, else null.
  };

  // Fills `stack_`. Returns false when the host cannot build it or it has nothing to play.
  bool build_stack(EngineKind kind);
  void announce_director();

  Build build_;
  Hooks hooks_;
  std::unique_ptr<Stack> stack_;
  std::uint64_t prior_presets_loaded_ = 0; // Of the stacks freed so far, like the next one.
  std::uint64_t prior_engine_switches_ = 0;
};

} // namespace spectrae::shell
