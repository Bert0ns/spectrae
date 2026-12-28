#include "shell/engine_stack.hpp"

#include "shell/controller.hpp"
#include "shell/settings_keeper.hpp"
#include "shell/visual_recovery.hpp"
#include "ui/words.hpp"

#include <exception>
#include <stdexcept>
#include <utility>

namespace spectrae::shell {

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

std::function<void(const core::PresetMetadata&)> broken_visual_message(Controller& controller) {
  return [&controller](const core::PresetMetadata& preset) {
    const std::string& label = preset.name.empty() ? preset.id : preset.name;
    controller.show_status_message(
        ui::words::kCouldNotLoad.in(controller.state().language, {label}));
  };
}

namespace {

const char* start_failure_message(EngineKind kind) {
  switch (kind) {
  case EngineKind::None:
    return "visualizer session failed to start";
  case EngineKind::Native:
    return "NativeShaderEngine failed to load any built-in preset";
  case EngineKind::ProjectM:
    return "ProjectMEngine failed to start";
  }
  return "visualizer session failed to start";
}

} // namespace

EngineStack::EngineStack(Build build, Hooks hooks)
    : build_(std::move(build)), hooks_(std::move(hooks)) {
  if (hooks_.log_warning == nullptr) {
    hooks_.log_warning = [](const std::string& /*text*/) {};
  }
}

bool EngineStack::build_stack(EngineKind kind) {
  stop();
  std::optional<EngineStackParts> parts = build_(kind);
  if (!parts) {
    return false;
  }
  auto stack = std::make_unique<Stack>();
  stack->kind = kind;
  stack->repository = std::move(parts->repository);
  stack->engine = std::move(parts->engine);
  if (kind == EngineKind::ProjectM) {
    auto both = std::make_unique<EngineSwitch>(std::move(stack->engine), std::move(parts->native));
    stack->engine_switch = both.get();
    stack->engine = std::move(both);
  }
  if (parts->work != nullptr && stack->engine != nullptr) {
    stack->engine = std::make_unique<MeteredEngine>(std::move(stack->engine), *parts->work);
  }
  stack->session = std::make_unique<app::Session>(*parts->clock, parts->audio, stack->engine.get(),
                                                  stack->repository.get(), nullptr, nullptr,
                                                  std::move(parts->director));
  app::Director& director = stack->session->director();
  apply_settings(director, parts->settings);
  director.set_on_preset_broken(std::move(parts->on_preset_broken));
  // With every preset hidden or skipped the stack is fine: Spectrum bars plays then.
  if (!stack->session->start() ||
      (parts->pick_first && !director.next_preset() && director.current_preset() == nullptr)) {
    if (kind == EngineKind::ProjectM) {
      hooks_.log_warning("ProjectMEngine could not load any preset from pack");
    }
    return false;
  }
  stack_ = std::move(stack);
  return true;
}

void EngineStack::announce_director() {
  if (hooks_.on_director) {
    hooks_.on_director(&session().director());
  }
}

void EngineStack::start(EngineKind kind) {
  if (!build_stack(kind)) {
    throw std::runtime_error(start_failure_message(kind));
  }
  announce_director();
}

bool EngineStack::try_start_projectm() {
  try {
    if (!build_stack(EngineKind::ProjectM)) {
      return false;
    }
  } catch (const std::exception& error) {
    hooks_.log_warning(std::string("ProjectMEngine init failed: ") + error.what());
    return false;
  }
  announce_director();
  return true;
}

void EngineStack::start_projectm_or_native() {
  if (!try_start_projectm()) {
    hooks_.log_warning("falling back from ProjectMEngine to NativeShaderEngine");
    start(EngineKind::Native);
  }
}

void EngineStack::stop() {
  if (!stack_) {
    return;
  }
  if (hooks_.on_director) {
    hooks_.on_director(nullptr);
  }
  prior_presets_loaded_ = presets_loaded();
  prior_engine_switches_ = engine_switches();
  stack_.reset();
}

void EngineStack::tick(const ports::RenderTarget& target, double frame_cost_ms) {
  if (kind() != EngineKind::ProjectM) {
    session().tick(target, frame_cost_ms);
    return;
  }
  if (tick_with_recovery(session(), target, frame_cost_ms, hooks_.log_warning)) {
    return;
  }
  hooks_.log_warning("falling back to " + hooks_.native_name + " until the next start");
  stop();
  ++prior_engine_switches_;
  start(EngineKind::Native);
  session().tick(target);
}

EngineKind EngineStack::shown_kind() const {
  const EngineSwitch* engine_switch = stack_->engine_switch;
  return engine_switch != nullptr && engine_switch->native_shown() ? EngineKind::Native
                                                                   : stack_->kind;
}

std::uint64_t EngineStack::presets_loaded() const {
  return prior_presets_loaded_ + (stack_ ? stack_->session->stats().presets_loaded : 0U);
}

std::uint64_t EngineStack::engine_switches() const {
  return prior_engine_switches_ +
         (stack_ && stack_->engine_switch != nullptr ? stack_->engine_switch->switches() : 0U);
}

} // namespace spectrae::shell
