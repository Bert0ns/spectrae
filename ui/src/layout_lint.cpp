#include "ui/layout_lint.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <queue>
#include <unordered_map>
#include <unordered_set>

namespace spectrae::ui {
namespace {

constexpr float kMinTouchDp = 48.0F;
constexpr float kTouchRoundingDp = 0.01F;
constexpr float kMinContrastRatio = 4.5F;
constexpr float kTvOverscanFraction = 0.05F;

float linearize_channel(std::uint8_t channel) noexcept {
  const float c = static_cast<float>(channel) / 255.0F;
  if (c <= 0.04045F) {
    return c / 12.92F;
  }
  return std::pow((c + 0.055F) / 1.055F, 2.4F);
}

ColorRgba composite_over(ColorRgba fg, ColorRgba bg) noexcept {
  if (fg.a == 255U) {
    return fg;
  }
  const float alpha = static_cast<float>(fg.a) / 255.0F;
  const float inv = 1.0F - alpha;
  auto blend = [alpha, inv](std::uint8_t f, std::uint8_t b) -> std::uint8_t {
    return static_cast<std::uint8_t>(
        std::lround(static_cast<float>(f) * alpha + static_cast<float>(b) * inv));
  };
  return ColorRgba{blend(fg.r, bg.r), blend(fg.g, bg.g), blend(fg.b, bg.b), 255U};
}

// The part of a widget that is on screen.
Rect visible_rect(const WidgetBox& w) noexcept {
  if (!w.clip_rect.has_value()) {
    return w.rect;
  }
  const Rect& clip = *w.clip_rect;
  const float x0 = std::max(w.rect.x, clip.x);
  const float y0 = std::max(w.rect.y, clip.y);
  const float x1 = std::min(w.rect.x + w.rect.w, clip.x + clip.w);
  const float y1 = std::min(w.rect.y + w.rect.h, clip.y + clip.h);
  return {x0, y0, std::max(0.0F, x1 - x0), std::max(0.0F, y1 - y0)};
}

bool contains(const Rect& outer, const Rect& inner) noexcept {
  constexpr float kRounding = 0.01F;
  return inner.x >= outer.x - kRounding && inner.y >= outer.y - kRounding &&
         inner.x + inner.w <= outer.x + outer.w + kRounding &&
         inner.y + inner.h <= outer.y + outer.h + kRounding;
}

// The fill behind the text of `layout.widgets[index]` over a pure white visual, the worst case for
// light text. Panels drawn earlier count when they lie behind the whole widget.
ColorRgba backdrop_over_white(const LayoutResult& layout, std::size_t index) noexcept {
  const WidgetBox& widget = layout.widgets[index];
  const Rect area = visible_rect(widget);
  ColorRgba color{255, 255, 255, 255};
  for (std::size_t i = 0; i < index; ++i) {
    const WidgetBox& below = layout.widgets[i];
    if (below.visible && contains(visible_rect(below), area)) {
      color = composite_over(below.bg_rgba, color);
    }
  }
  return composite_over(widget.bg_rgba, color);
}

} // namespace

float relative_luminance(ColorRgba color) noexcept {
  const float r = linearize_channel(color.r);
  const float g = linearize_channel(color.g);
  const float b = linearize_channel(color.b);
  return 0.2126F * r + 0.7152F * g + 0.0722F * b;
}

float contrast_ratio(ColorRgba fg, ColorRgba bg) noexcept {
  const ColorRgba effective_fg = composite_over(fg, bg);
  const float l_fg = relative_luminance(effective_fg);
  const float l_bg = relative_luminance(bg);
  const float l1 = std::max(l_fg, l_bg);
  const float l2 = std::min(l_fg, l_bg);
  return (l1 + 0.05F) / (l2 + 0.05F);
}

std::string_view lint_rule_name(LintRule rule) noexcept {
  switch (rule) {
  case LintRule::TextOverflow:
    return "text_overflow";
  case LintRule::TvOverscanSafeArea:
    return "tv_overscan";
  case LintRule::FocusReachability:
    return "focus_reachability";
  case LintRule::TouchTargetSize:
    return "touch_target_size";
  case LintRule::ContrastRatio:
    return "contrast_ratio";
  }
  return "unknown";
}

LintReport lint_layout(const LayoutResult& layout) {
  LintReport report;

  const float vp_w = static_cast<float>(layout.viewport.width);
  const float vp_h = static_cast<float>(layout.viewport.height);
  const float safe_min_x = kTvOverscanFraction * vp_w;
  const float safe_max_x = (1.0F - kTvOverscanFraction) * vp_w;
  const float safe_min_y = kTvOverscanFraction * vp_h;
  const float safe_max_y = (1.0F - kTvOverscanFraction) * vp_h;

  std::unordered_set<std::string> focusable_ids;

  for (std::size_t index = 0; index < layout.widgets.size(); ++index) {
    const WidgetBox& w = layout.widgets[index];
    if (!w.visible) {
      continue;
    }

    // 1. Text overflow
    if (!w.label.empty() &&
        (w.available_text_width_px < 0.0F || w.text_width_px > w.available_text_width_px)) {
      report.text_overflow_ok = false;
      report.violations.push_back(LintViolation{
          .rule = LintRule::TextOverflow,
          .widget_id = w.id,
          .message = "text width " + std::to_string(w.text_width_px) + "px exceeds available " +
                     std::to_string(w.available_text_width_px) + "px",
      });
    }

    const Rect shown = visible_rect(w);
    const bool clipped_away = w.clip_rect.has_value() && (shown.w <= 0.0F || shown.h <= 0.0F);

    // 2. TV overscan safe area (5%). The picture and the cards that scroll past the edge may reach
    // into it.
    if (layout.viewport.is_tv && !clipped_away && !w.overscan_exempt) {
      const float x1 = shown.x;
      const float y1 = shown.y;
      const float x2 = shown.x + shown.w;
      const float y2 = shown.y + shown.h;
      if (x2 <= x1 || y2 <= y1 || x1 < safe_min_x || y1 < safe_min_y || x2 > safe_max_x ||
          y2 > safe_max_y) {
        report.tv_overscan_ok = false;
        report.violations.push_back(LintViolation{
            .rule = LintRule::TvOverscanSafeArea,
            .widget_id = w.id,
            .message = "widget box outside 5% TV overscan safe area",
        });
      }
    }

    // 4. Touch targets >= 48dp
    if (layout.input_mode == InputMode::Touch && (w.touch_target || w.focusable)) {
      const float min_px = std::min(w.rect.w, w.rect.h);
      const float min_dp =
          layout.viewport.density_scale > 0.0F ? min_px / layout.viewport.density_scale : 0.0F;
      if (min_dp < kMinTouchDp - kTouchRoundingDp) {
        report.touch_target_size_ok = false;
        report.violations.push_back(LintViolation{
            .rule = LintRule::TouchTargetSize,
            .widget_id = w.id,
            .message = "touch target " + std::to_string(min_dp) + "dp is below 48dp minimum",
        });
      }
    }

    // 5. WCAG 2.1 contrast >= 4.5:1 over a white visual
    if (!clipped_away && (!w.label.empty() || w.focusable || w.touch_target)) {
      const float ratio = contrast_ratio(w.fg_rgba, backdrop_over_white(layout, index));
      if (ratio < kMinContrastRatio) {
        report.contrast_ratio_ok = false;
        report.violations.push_back(LintViolation{
            .rule = LintRule::ContrastRatio,
            .widget_id = w.id,
            .message = "WCAG contrast ratio " + std::to_string(ratio) + " is below 4.5:1",
        });
      }
    }

    if (w.focusable) {
      focusable_ids.insert(w.id);
    }

    // The outline and the larger card of the focused widget stay inside the safe area, however
    // far its row scrolls.
    if (layout.viewport.is_tv && layout.focus_visible && !clipped_away && w.focusable &&
        w.id == layout.focused_id) {
      const Rect around = w.focus_rect.value_or(w.rect);
      const float reach = layout.focus_outset_px;
      if (around.x - reach < safe_min_x || around.y - reach < safe_min_y ||
          around.x + around.w + reach > safe_max_x || around.y + around.h + reach > safe_max_y) {
        report.tv_overscan_ok = false;
        report.violations.push_back(LintViolation{
            .rule = LintRule::TvOverscanSafeArea,
            .widget_id = w.id,
            .message = "focus outline outside 5% TV overscan safe area",
        });
      }
    }
  }

  // 3. Focus reachability in DPad mode
  if (layout.input_mode == InputMode::DPad && !focusable_ids.empty()) {
    if (layout.focused_id.empty() || !focusable_ids.contains(layout.focused_id)) {
      report.focus_reachability_ok = false;
      report.violations.push_back(LintViolation{
          .rule = LintRule::FocusReachability,
          .widget_id = layout.focused_id,
          .message = "focused_id is not a visible focusable widget",
      });
    }

    std::unordered_map<std::string, const FocusLink*> links_by_id;
    for (const FocusLink& link : layout.focus_links) {
      links_by_id[link.from] = &link;
    }

    const std::string& start_id =
        !layout.initial_focus_id.empty() ? layout.initial_focus_id : layout.focused_id;
    std::unordered_set<std::string> visited;
    std::queue<std::string> frontier;
    if (!start_id.empty() && focusable_ids.contains(start_id)) {
      visited.insert(start_id);
      frontier.push(start_id);
    }

    while (!frontier.empty()) {
      const std::string cur = std::move(frontier.front());
      frontier.pop();
      const auto it = links_by_id.find(cur);
      if (it == links_by_id.end()) {
        continue;
      }
      const FocusLink* link = it->second;
      for (const std::string* next : {&link->up, &link->down, &link->left, &link->right}) {
        if (!next->empty() && focusable_ids.contains(*next) && !visited.contains(*next)) {
          visited.insert(*next);
          frontier.push(*next);
        }
      }
    }

    for (const std::string& id : focusable_ids) {
      if (!visited.contains(id)) {
        report.focus_reachability_ok = false;
        report.violations.push_back(LintViolation{
            .rule = LintRule::FocusReachability,
            .widget_id = id,
            .message = "focusable widget unreachable via D-pad focus graph",
        });
      }
    }
  }

  return report;
}

} // namespace spectrae::ui
