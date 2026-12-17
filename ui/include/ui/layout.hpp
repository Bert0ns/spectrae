#pragma once

#include "ui/text.hpp"
#include "ui/theme.hpp"
#include "ui/ui_state.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace spectrae::ui {

struct Rect {
  float x = 0.0F;
  float y = 0.0F;
  float w = 0.0F;
  float h = 0.0F;
};

struct WidgetBox {
  std::string id;
  std::string label;
  Rect rect{};
  std::optional<Rect> clip_rect;
  ColorRgba fg_rgba{};
  ColorRgba bg_rgba{};
  ColorRgba border_rgba{};
  bool focusable = false;
  bool touch_target = false;
  bool visible = true;
  bool active = false;
  bool center_text = true;
  float text_width_px = 0.0F;
  float available_text_width_px = 0.0F;
  TextStyle text_style = TextStyle::Label;
  float corner_radius = 8.0F;
};

struct FocusLink {
  std::string from;
  std::string up;
  std::string down;
  std::string left;
  std::string right;
};

struct DrawRectCmd {
  Rect rect{};
  std::optional<Rect> clip_rect;
  ColorRgba fill_rgba{};
  ColorRgba border_rgba{};
  float border_width = 0.0F;
  float corner_radius = 0.0F;
  bool is_focus_ring = false;
};

// One line of text. `x`, `y` is the top left corner of the line box; a positive `max_width` cuts
// the text off there.
struct DrawTextCmd {
  std::string text;
  float x = 0.0F;
  float y = 0.0F;
  float max_width = 0.0F;
  std::optional<Rect> clip_rect;
  ColorRgba color_rgba{};
  TextStyle style = TextStyle::Label;
  float density = 1.0F;
};

struct DrawList {
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::vector<DrawRectCmd> rects;
  std::vector<DrawTextCmd> texts;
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
