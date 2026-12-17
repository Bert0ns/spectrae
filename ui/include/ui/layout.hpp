#pragma once

#include "ui/draw_list.hpp"
#include "ui/text.hpp"
#include "ui/theme.hpp"
#include "ui/ui_state.hpp"

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace spectrae::ui {

struct WidgetBox {
  std::string id;
  std::string label;
  Rect rect{};
  std::optional<Rect> clip_rect;
  ColorRgba fg_rgba{};
  ColorRgba bg_rgba{};
  bool focusable = false;
  bool touch_target = false;
  bool visible = true;
  bool active = false;
  bool center_text = true;
  float text_width_px = 0.0F;
  float available_text_width_px = 0.0F;
  TextStyle text_style = TextStyle::Label;
  float text_density = 1.0F; // Pixels per dp of the label: text_density() or less.
  float corner_radius = 8.0F;
};

struct FocusLink {
  std::string from;
  std::string up{};
  std::string down{};
  std::string left{};
  std::string right{};
};

struct DrawerScrollInfo {
  bool open = false;
  Rect drawer_rect{};
  Rect list_rect{};
  float content_height = 0.0F;
  float scroll_offset = 0.0F;
  float max_scroll = 0.0F;
  float item_stride = 0.0F;
};

struct LayoutResult {
  Viewport viewport{};
  InputMode input_mode = InputMode::Pointer;
  bool overlay_visible = true;
  bool visual_covered = false; // An opaque background fills the viewport.
  bool focus_visible = false;  // Draw the ring around focused_id.
  std::string initial_focus_id;
  std::string focused_id;
  DrawerScrollInfo drawer_scroll{};
  std::vector<WidgetBox> widgets;
  std::vector<FocusLink> focus_links;
  DrawList draw_list;
};

[[nodiscard]] DrawList build_draw_list(const LayoutResult& layout,
                                       const UiTheme& theme = default_dark_theme());

[[nodiscard]] LayoutResult compute_layout(const UiState& state, const Viewport& viewport,
                                          InputMode input_mode,
                                          const UiTheme& theme = default_dark_theme());

[[nodiscard]] std::string apply_dpad_sequence(const LayoutResult& layout, std::string initial_focus,
                                              std::span<const DPadKey> keys);

} // namespace spectrae::ui
