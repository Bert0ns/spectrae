#pragma once

#include "ui/layout.hpp"
#include "ui/layout_lint.hpp"
#include "ui/ui_state.hpp"

#include <string>
#include <vector>

namespace spectrae::ui {

struct SceneSpec {
  std::string id;
  std::string description;
  UiState state;
  std::vector<DPadKey> dpad_sequence;
};

struct SceneEvaluation {
  LayoutResult layout;
  LintReport lint;
  std::vector<std::string> focus_chain;
};

[[nodiscard]] std::vector<SceneSpec> default_scenes();
[[nodiscard]] SceneEvaluation evaluate_scene(const SceneSpec& scene, const Viewport& viewport);

} // namespace spectrae::ui
