#pragma once

#include "ui/layout.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace spectrae::ui {

enum class LintRule {
  TextOverflow,
  TvOverscanSafeArea,
  FocusReachability,
  TouchTargetSize,
  ContrastRatio,
};

struct LintViolation {
  LintRule rule = LintRule::TextOverflow;
  std::string widget_id;
  std::string message;
};

struct LintReport {
  bool text_overflow_ok = true;
  bool tv_overscan_ok = true;
  bool focus_reachability_ok = true;
  bool touch_target_size_ok = true;
  bool contrast_ratio_ok = true;
  std::vector<LintViolation> violations;

  [[nodiscard]] bool passed() const noexcept {
    return violations.empty();
  }
};

[[nodiscard]] float relative_luminance(ColorRgba color) noexcept;
[[nodiscard]] float contrast_ratio(ColorRgba fg, ColorRgba bg) noexcept;
[[nodiscard]] std::string_view lint_rule_name(LintRule rule) noexcept;

// Contrast is measured with the panels behind each label composited over a pure white visual.
[[nodiscard]] LintReport lint_layout(const LayoutResult& layout);

} // namespace spectrae::ui
