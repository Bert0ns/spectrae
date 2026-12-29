#include "shell/motion_model.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <memory>
#include <utility>
#include <vector>

namespace spectrae::shell {
namespace {

constexpr double kMotionSeconds = 0.22;
// The faintest an open surface is drawn.
constexpr double kRevealFloor = 0.05;

} // namespace

// Eases every surface out to its place, or out of sight, always from where it is now.
void MotionModel::advance(ui::UiState& state, bool reduced_motion, double dt_seconds) {
  const double step = reduced_motion ? 1.0 : dt_seconds / kMotionSeconds;
  const std::size_t panel = ui::panel_surface(state.screen);
  const std::size_t message = ui::message_surface(state.screen);
  for (std::size_t surface = 0; surface < motions_.size(); ++surface) {
    Motion& motion = motions_[surface];
    const bool shown = surface == message ? state.message != ui::UiMessage::None : surface == panel;
    if (shown != motion.shown) {
      motion = {.shown = shown, .value = motion.value, .from = motion.value, .time = 0.0};
    }
    if (motion.time < 1.0) {
      motion.time = std::min(motion.time + step, 1.0);
      const double left = 1.0 - motion.time;
      const double target = shown ? 1.0 : 0.0;
      motion.value = target + (motion.from - target) * left * left * left;
    }
    if (!shown && motion.time >= 1.0) {
      state.leaving[surface].reset();
    }
  }
  // At rest the controls are an ordinary panel again, which fades when it goes.
  if (!drawer_pull_ && motions_[ui::panel_surface(ui::UiScreen::Controls)].time >= 1.0) {
    state.controls_pulled = false;
  }
}

void MotionModel::project_to(ui::UiState& state, bool reduced_motion) const {
  const ui::Surface message_surface = ui::message_surface(state.screen);
  if (state.message != ui::UiMessage::None) {
    state.leaving[message_surface].reset();
  }
  for (std::size_t surface = 0; surface < motions_.size(); ++surface) {
    // Never quite 0 while open, so the first frame already draws something.
    const bool shown = surface == ui::panel_surface(state.screen) ||
                       (surface == message_surface && state.message != ui::UiMessage::None);
    const Motion& motion = motions_[surface];
    double reveal = motion.value;
    if (shown && !motion.by_hand) {
      reveal = reduced_motion ? 1.0 : std::max(reveal, kRevealFloor);
    }
    state.reveals[surface] = static_cast<float>(reveal);
  }
}

void MotionModel::leave_behind(ui::UiState& state, ui::Surface surface,
                               const ui::LayoutResult& current) {
  if (current.viewport.reduced_motion || surface == ui::kStill || motions_[surface].value <= 0.0) {
    return;
  }
  std::vector<ui::DrawCmd> commands;
  for (const ui::DrawCmd& command : current.draw_list.commands) {
    if (ui::surface_of(command) == surface) {
      commands.push_back(command);
    }
  }
  if (!commands.empty()) {
    state.leaving[surface] = std::make_shared<const std::vector<ui::DrawCmd>>(std::move(commands));
  }
}

float MotionModel::replace_drawers(ui::UiState& state, ui::Surface next, const ui::DrawList& list) {
  float shown = 0.0F;
  for (std::size_t i = 0; i < ui::kUiScreenCount; ++i) {
    const auto panel = static_cast<ui::Surface>(i);
    if (list.drawers[panel] <= 0.0F || panel == next) {
      continue;
    }
    const float offset = ui::reveal_of(panel, state.reveals, list).offset;
    shown = std::max(shown, list.drawers[panel] - offset);
    std::vector<ui::DrawCmd> commands;
    for (const ui::DrawCmd& command : list.commands) {
      if (ui::surface_of(command) == panel) {
        commands.push_back(ui::apply_reveal(command, {.opacity = 1.0F, .offset = offset}));
      }
    }
    state.leaving[panel] = std::make_shared<const std::vector<ui::DrawCmd>>(std::move(commands));
    motions_[panel] = {.shown = true, .value = 1.0, .from = 1.0};
  }
  return shown;
}

float MotionModel::prepare_screen_change(ui::UiState& state, ui::UiScreen screen,
                                         const ui::LayoutResult& current) {
  let_go_of_drawer(current.viewport.reduced_motion);
  const bool from_drawer = ui::is_drawer(state.screen, current.viewport, current.input_mode);
  const bool to_drawer = ui::is_drawer(screen, current.viewport, current.input_mode);
  const float replaced = to_drawer && !current.viewport.reduced_motion
                             ? replace_drawers(state, ui::panel_surface(screen), current.draw_list)
                             : 0.0F;
  if (from_drawer && !to_drawer) {
    // Those that still fade on this one would stay behind while it slides down.
    for (std::size_t panel = 0; panel < ui::kUiScreenCount; ++panel) {
      if (panel != ui::panel_surface(state.screen)) {
        state.leaving[panel].reset();
        motions_[panel] = {};
      }
    }
  }
  if (!from_drawer || !to_drawer) {
    leave_behind(state, ui::panel_surface(state.screen), current);
  }
  leave_behind(state, ui::message_surface(state.screen), current);
  state.leaving[ui::panel_surface(screen)].reset();
  if (screen == ui::UiScreen::FirstRun) {
    // The warning about flashing comes before any visual, so nothing may show through it.
    motions_[ui::panel_surface(screen)] = {.shown = true, .value = 1.0, .from = 1.0};
  }
  return replaced;
}

void MotionModel::start_replacement(ui::Surface panel, float height_px, float replaced_px) {
  // From the same upper edge up to its own, or at once where it is lower.
  const double value = height_px > replaced_px
                           ? static_cast<double>(replaced_px) / static_cast<double>(height_px)
                           : 1.0;
  motions_[panel] = {.shown = true, .value = value, .from = value, .time = value < 1.0 ? 0.0 : 1.0};
}

bool MotionModel::grab_drawer(ui::UiState& state, const ui::LayoutResult& current) {
  const bool controls = state.screen == ui::UiScreen::Controls && current.drawer_rect.h > 0.0F;
  if (!controls && !ui::is_drawer(state.screen, current.viewport, current.input_mode)) {
    return false;
  }
  const ui::Surface panel = ui::panel_surface(state.screen);
  auto from = static_cast<double>(state.reveals[panel]);
  auto height = static_cast<double>(current.draw_list.drawers[panel]);
  if (controls) {
    height = static_cast<double>(current.draw_list.height) - current.drawer_rect.y;
    if (!state.controls_pulled && height > 0.0) {
      // Still on their way in, they stay where they are.
      from = 1.0 - (1.0 - from) * current.draw_list.slide_distance / height;
      state.controls_pulled = true;
    }
  }
  drawer_pull_ = {.panel = panel, .from = from, .height_px = height};
  return pull_drawer(0.0F);
}

bool MotionModel::pull_drawer(float distance_px) {
  if (!drawer_pull_ || !(drawer_pull_->height_px > 0.0) || !std::isfinite(distance_px)) {
    return false;
  }
  const double value = std::clamp(
      drawer_pull_->from - static_cast<double>(distance_px) / drawer_pull_->height_px, 0.0, 1.0);
  motions_[drawer_pull_->panel] = {.shown = true, .value = value, .from = value, .by_hand = true};
  return true;
}

void MotionModel::let_go_of_drawer(bool reduced_motion) {
  const auto pull = std::exchange(drawer_pull_, std::nullopt);
  if (!pull) {
    return;
  }
  Motion& motion = motions_[pull->panel];
  if (reduced_motion) {
    motion.value = motion.from = 1.0;
  } else {
    motion.time = 0.0;
  }
}

// What is leaving was drawn for another viewport: everything is at its end at once.
void MotionModel::drop_motion(ui::UiState& state) {
  drawer_pull_.reset();
  state.leaving = {};
  state.controls_pulled = false;
  for (Motion& motion : motions_) {
    motion.value = motion.from = motion.shown ? 1.0 : 0.0;
    motion.time = 1.0;
  }
}

} // namespace spectrae::shell
