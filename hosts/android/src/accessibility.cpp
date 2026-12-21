#include "hosts/android/accessibility.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace spectrae::hosts::android {
namespace {

using desktop::DesktopController;
using desktop::HostRequest;

constexpr std::string_view kVisualId = "a11y_visual";
constexpr std::string_view kLibraryGridId = "a11y_library_grid";
constexpr std::string_view kLibraryChipsId = "a11y_library_chips";
constexpr std::string_view kSettingsId = "a11y_settings";
constexpr std::string_view kBassSliderId = "settings_bass_slider";
constexpr std::string_view kCountdown = "next in ";
// How much of a scrollable area one scroll action moves.
constexpr float kScrollPage = 0.8F;
constexpr int kBassStep = 10;

bool actionable(const ui::WidgetBox& widget) {
  return widget.visible && !widget.passive && (widget.focusable || widget.touch_target);
}

// The label without its countdown, which changes every second.
std::string without_countdown(std::string label) {
  const std::size_t at = label.find(kCountdown);
  if (at == 0U) {
    return {};
  }
  if (at != std::string::npos && at >= 2U && label.compare(at - 2U, 2U, ", ") == 0) {
    label.erase(at - 2U);
  }
  return label;
}

bool contains(const ui::Rect& rect, float x, float y) {
  return x >= rect.x && y >= rect.y && x < rect.x + rect.w && y < rect.y + rect.h;
}

// The visible part of `rect` in whole pixels, inside the viewport and `clip`.
std::optional<PixelBounds> visible_bounds(const ui::Rect& rect, const std::optional<ui::Rect>& clip,
                                          const ui::Viewport& viewport) {
  float left = std::max(rect.x, 0.0F);
  float top = std::max(rect.y, 0.0F);
  float right = std::min(rect.x + rect.w, static_cast<float>(viewport.width));
  float bottom = std::min(rect.y + rect.h, static_cast<float>(viewport.height));
  if (clip.has_value()) {
    left = std::max(left, clip->x);
    top = std::max(top, clip->y);
    right = std::min(right, clip->x + clip->w);
    bottom = std::min(bottom, clip->y + clip->h);
  }
  const PixelBounds bounds{static_cast<int>(std::floor(left)), static_cast<int>(std::floor(top)),
                           static_cast<int>(std::ceil(right)), static_cast<int>(std::ceil(bottom))};
  if (bounds.right <= bounds.left || bounds.bottom <= bounds.top) {
    return std::nullopt;
  }
  return bounds;
}

std::uint32_t scroll_actions(float offset, float max_scroll) {
  std::uint32_t actions = 0;
  if (offset < max_scroll) {
    actions |= kAccessibilityScrollForward;
  }
  if (offset > 0.0F) {
    actions |= kAccessibilityScrollBackward;
  }
  return actions;
}

void add_area(std::vector<AccessibilityNode>& nodes, std::string_view id, std::string label,
              const ui::Rect& rect, const ui::Viewport& viewport, float offset, float max_scroll) {
  if (max_scroll <= 0.0F) {
    return;
  }
  if (const std::optional<PixelBounds> bounds = visible_bounds(rect, std::nullopt, viewport)) {
    nodes.push_back({.virtual_id = accessibility_virtual_id(id),
                     .widget_id = std::string(id),
                     .label = std::move(label),
                     .role = AccessibilityRole::List,
                     .bounds = *bounds,
                     .actions = scroll_actions(offset, max_scroll)});
  }
}

const ui::WidgetBox* find_widget(const ui::LayoutResult& layout, std::string_view id) {
  for (const ui::WidgetBox& widget : layout.widgets) {
    if (widget.visible && widget.id == id) {
      return &widget;
    }
  }
  return nullptr;
}

} // namespace

int accessibility_virtual_id(std::string_view widget_id) noexcept {
  std::uint32_t hash = 2166136261U; // FNV-1a.
  for (const char c : widget_id) {
    hash ^= static_cast<std::uint8_t>(c);
    hash *= 16777619U;
  }
  return static_cast<int>(hash & 0x3FFFFFFFU);
}

std::vector<AccessibilityNode> accessibility_nodes(const ui::LayoutResult& layout) {
  std::vector<AccessibilityNode> nodes;
  const ui::Viewport& viewport = layout.viewport;
  if (!layout.overlay_visible && !layout.visual_covered) {
    nodes.push_back(
        {.virtual_id = accessibility_virtual_id(kVisualId),
         .widget_id = std::string(kVisualId),
         .label = "Show controls",
         .role = AccessibilityRole::Button,
         .bounds = {0, 0, static_cast<int>(viewport.width), static_cast<int>(viewport.height)},
         .actions = kAccessibilityClick});
  }
  if (layout.settings_scroll.open) {
    const ui::SettingsScrollInfo& s = layout.settings_scroll;
    add_area(nodes, kSettingsId, "Settings", s.content_rect, viewport, s.scroll_offset,
             s.max_scroll);
  }
  if (layout.library_scroll.open && !viewport.is_tv) {
    const ui::LibraryScrollInfo& s = layout.library_scroll;
    add_area(nodes, kLibraryChipsId, "Filters", s.chips_rect, viewport, s.chips_scroll_offset,
             s.chips_max_scroll);
    add_area(nodes, kLibraryGridId, "Visuals", s.grid_rect, viewport, s.scroll_offset,
             s.max_scroll);
  }

  std::vector<const ui::WidgetBox*> targets;
  for (const ui::WidgetBox& widget : layout.widgets) {
    if (actionable(widget)) {
      targets.push_back(&widget);
    }
  }
  // Text drawn on a button (a switch row's title and explanation) is read as part of it.
  std::vector<std::pair<std::string, std::string>> covered; // Button id, text.
  for (const ui::WidgetBox& widget : layout.widgets) {
    if (!widget.visible) {
      continue;
    }
    AccessibilityNode node;
    node.virtual_id = accessibility_virtual_id(widget.id);
    node.widget_id = widget.id;
    node.selected = widget.active;
    node.focused = layout.focus_visible && widget.id == layout.focused_id;
    if (actionable(widget)) {
      // The accessible label names the row a short button such as "Change" belongs to.
      node.label = without_countdown(widget.accessible_label.empty() ? widget.label
                                                                     : widget.accessible_label);
      if (widget.id == kBassSliderId) {
        node.role = AccessibilityRole::Slider;
        node.actions = kAccessibilityScrollForward | kAccessibilityScrollBackward;
      } else {
        node.role = AccessibilityRole::Button;
        node.actions = kAccessibilityClick;
      }
      if (widget.focusable) {
        node.actions |= kAccessibilityFocus;
      }
    } else {
      if (widget.label.empty() || !widget.focus_owner.empty()) {
        continue;
      }
      const float cx = widget.rect.x + widget.rect.w * 0.5F;
      const float cy = widget.rect.y + widget.rect.h * 0.5F;
      const auto target = std::find_if(targets.rbegin(), targets.rend(), [cx, cy](const auto* w) {
        return contains(w->rect, cx, cy);
      });
      if (target != targets.rend()) {
        covered.emplace_back((*target)->id, without_countdown(widget.label));
        continue;
      }
      node.label = without_countdown(widget.label);
      node.role = AccessibilityRole::Text;
    }
    if (node.label.empty()) {
      continue;
    }
    const std::optional<PixelBounds> bounds =
        visible_bounds(widget.rect, widget.clip_rect, viewport);
    if (!bounds) {
      continue;
    }
    node.bounds = *bounds;
    nodes.push_back(std::move(node));
  }
  for (const auto& [id, text] : covered) {
    const auto node = std::find_if(nodes.begin(), nodes.end(),
                                   [&id](const AccessibilityNode& n) { return n.widget_id == id; });
    if (node != nodes.end() && !text.empty() && node->label.find(text) == std::string::npos) {
      node->label += ", " + text;
    }
  }
  return nodes;
}

HostRequest perform_accessibility_action(DesktopController& controller, std::string_view widget_id,
                                         AccessibilityAction action) {
  const bool forward = action == AccessibilityAction::ScrollForward;
  const bool scroll = forward || action == AccessibilityAction::ScrollBackward;
  const float sign = forward ? 1.0F : -1.0F;
  if (widget_id == kVisualId) {
    return action == AccessibilityAction::Click ? controller.dispatch(ui::UiAction::ShowOverlay)
                                                : HostRequest::None;
  }
  const ui::LayoutResult layout = controller.layout();
  if (widget_id == kLibraryGridId || widget_id == kLibraryChipsId || widget_id == kSettingsId) {
    if (!scroll) {
      return HostRequest::None;
    }
    if (widget_id == kLibraryGridId) {
      controller.scroll_library(sign * kScrollPage * layout.library_scroll.grid_rect.h);
    } else if (widget_id == kLibraryChipsId) {
      controller.scroll_library_chips(sign * kScrollPage * layout.library_scroll.chips_rect.w);
    } else {
      controller.scroll_settings(sign * kScrollPage * layout.settings_scroll.content_rect.h);
    }
    return HostRequest::None;
  }
  const ui::WidgetBox* widget = find_widget(layout, widget_id);
  if (widget == nullptr || !actionable(*widget)) {
    return HostRequest::None;
  }
  switch (action) {
  case AccessibilityAction::Click:
    return controller.press_widget(widget_id);
  case AccessibilityAction::Focus:
    controller.focus_widget(widget_id);
    return HostRequest::None;
  case AccessibilityAction::ScrollForward:
  case AccessibilityAction::ScrollBackward:
    if (widget_id == kBassSliderId) {
      const int step = forward ? kBassStep : -kBassStep;
      return controller.dispatch(ui::UiAction::SetBassReaction,
                                 {.percent = controller.settings().bass_reaction_percent + step});
    }
    return HostRequest::None;
  }
  return HostRequest::None;
}

std::string announcement_text(ui::UiMessage message, ui::InputMode mode) {
  return std::string(ui::message_text(message, mode));
}

std::vector<AccessibilityNode> AccessibilityBridge::nodes() const {
  const std::lock_guard lock(mutex_);
  return nodes_;
}

void AccessibilityBridge::queue_action(int virtual_id, AccessibilityAction action) {
  const std::lock_guard lock(mutex_);
  pending_.push_back({virtual_id, action});
}

std::vector<HostRequest> AccessibilityBridge::apply_actions(DesktopController& controller) {
  std::vector<HostRequest> requests;
  if (!was_active_) {
    return requests; // update() turns the bridge on first.
  }
  std::vector<std::pair<std::string, AccessibilityAction>> work;
  {
    const std::lock_guard lock(mutex_);
    for (const Pending& pending : pending_) {
      const auto node = std::find_if(nodes_.begin(), nodes_.end(), [&](const AccessibilityNode& n) {
        return n.virtual_id == pending.virtual_id;
      });
      if (node != nodes_.end()) {
        work.emplace_back(node->widget_id, pending.action);
      }
    }
    pending_.clear();
  }
  for (const auto& [id, action] : work) {
    const HostRequest request = perform_accessibility_action(controller, id, action);
    if (request != HostRequest::None) {
      requests.push_back(request);
    }
  }
  return requests;
}

void AccessibilityBridge::reset() {
  was_active_ = false;
  seen_revision_.reset();
  seen_message_ = ui::UiMessage::None;
  const std::lock_guard lock(mutex_);
  nodes_.clear();
  pending_.clear();
}

AccessibilityBridge::Update AccessibilityBridge::update(DesktopController& controller) {
  const bool active = active_.load(std::memory_order_acquire);
  if (active != was_active_) {
    was_active_ = active;
    controller.set_screen_reader_active(active);
    seen_revision_.reset();
    seen_message_ = controller.state().message;
    seen_custom_ = controller.state().custom_message;
    const std::lock_guard lock(mutex_);
    pending_.clear(); // Taps from before the switch.
    if (!active) {
      nodes_.clear();
      return {.nodes_changed = true, .announcement = {}};
    }
  }
  if (!active) {
    return {};
  }
  Update result;
  const ui::UiMessage message = controller.state().message;
  const std::string& custom = controller.state().custom_message;
  if (message != seen_message_ || (message == ui::UiMessage::Custom && custom != seen_custom_)) {
    seen_message_ = message;
    seen_custom_ = custom;
    result.announcement = message == ui::UiMessage::Custom
                              ? custom
                              : announcement_text(message, controller.input_mode());
  }
  if (seen_revision_ != controller.revision()) {
    seen_revision_ = controller.revision();
    std::vector<AccessibilityNode> fresh = accessibility_nodes(controller.layout());
    const std::lock_guard lock(mutex_);
    if (fresh != nodes_) {
      nodes_ = std::move(fresh);
      result.nodes_changed = true;
    }
  }
  return result;
}

} // namespace spectrae::hosts::android
