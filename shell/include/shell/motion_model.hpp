#pragma once

#include "ui/layout.hpp"

#include <array>
#include <optional>

namespace spectrae::shell {

// Used on the host's render/input thread. Writes only the animation fields of UiState.
class MotionModel {
public:
  void advance(ui::UiState& state, bool reduced_motion, double dt_seconds);
  void project_to(ui::UiState& state, bool reduced_motion) const;
  void drop_motion(ui::UiState& state);

  void leave_behind(ui::UiState& state, ui::Surface surface, const ui::LayoutResult& current);
  // Captures outgoing surfaces before the screen changes. Returns the visible height of the old
  // drawer, which the caller passes to start_replacement once the new drawer has been laid out.
  float prepare_screen_change(ui::UiState& state, ui::UiScreen next,
                              const ui::LayoutResult& current);
  void start_replacement(ui::Surface panel, float height_px, float replaced_px);

  // These return true when the reveal needs to be projected into UiState. grab_drawer() takes a
  // drawer, or the controls where `current` lets a finger pull them.
  bool grab_drawer(ui::UiState& state, const ui::LayoutResult& current);
  bool pull_drawer(float distance_px);
  void let_go_of_drawer(bool reduced_motion);
  [[nodiscard]] bool holding_drawer() const {
    return drawer_pull_.has_value();
  }

private:
  struct Motion {
    bool shown = false;
    double value = 0.0;   // How far it has come in, 0 to 1.
    double from = 0.0;    // Reveal when the running motion began.
    double time = 1.0;    // Fraction of the motion's duration that has passed.
    bool by_hand = false; // A finger set the reveal, so it is drawn as it is.
  };
  struct DrawerPull {
    ui::Surface panel;
    double from;
    double height_px;
  };

  float replace_drawers(ui::UiState& state, ui::Surface next, const ui::DrawList& list);

  std::array<Motion, ui::kSurfaceCount> motions_{};
  std::optional<DrawerPull> drawer_pull_;
};

} // namespace spectrae::shell
