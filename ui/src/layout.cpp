#include "ui/layout.hpp"

#include "layout_parts.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

namespace spectrae::ui {
namespace {

// Narrower screens are laid out at this width and scaled down.
constexpr float kMinLayoutWidthDp = 320.0F;
constexpr float kWideDockMinWidthDp = 600.0F;
constexpr float kBarMinPointerWidthDp = 840.0F;
constexpr float kBarMinLandscapeWidthDp = 680.0F;
constexpr float kBarMaxLandscapeHeightDp = 600.0F;
// The TV safe area: 64 and 36 dp at 1280x720 are the 5% the overscan lint asks for.
constexpr float kTvMarginXDp = 64.0F;
constexpr float kTvMarginYDp = 36.0F;
constexpr float kTvMarginFraction = 0.05F;
constexpr float kPanelSlideDp = 18.0F;

const WidgetBox* find_focusable_widget(const LayoutResult& layout, std::string_view id) {
  for (const WidgetBox& w : layout.widgets) {
    if (w.visible && w.focusable && w.id == id) {
      return &w;
    }
  }
  return nullptr;
}

const FocusLink* find_link(const LayoutResult& layout, std::string_view id) {
  for (const FocusLink& link : layout.focus_links) {
    if (link.from == id) {
      return &link;
    }
  }
  return nullptr;
}

float density_of(const Viewport& viewport) noexcept {
  return viewport.density_scale > 0.0F ? viewport.density_scale : 1.0F;
}

Rect safe_rect(const Viewport& viewport) noexcept {
  const Insets& insets = viewport.insets;
  const float left = std::max(insets.left, 0.0F);
  const float top = std::max(insets.top, 0.0F);
  return {
      left, top,
      std::max(0.0F, static_cast<float>(viewport.width) - left - std::max(insets.right, 0.0F)),
      std::max(0.0F, static_cast<float>(viewport.height) - top - std::max(insets.bottom, 0.0F))};
}

detail::Frame frame_for(LayoutResult& result, const UiState& state, const UiTheme& theme) {
  const Viewport& viewport = result.viewport;
  detail::Frame frame{.state = state, .theme = theme, .result = result};
  frame.form = form_factor(viewport, result.input_mode);
  frame.dp = density_of(viewport);
  frame.text = text_density(viewport);
  frame.safe = safe_rect(viewport);
  frame.width_dp = frame.safe.w / frame.dp;
  if (viewport.is_tv) {
    const float width = static_cast<float>(viewport.width);
    const float height = static_cast<float>(viewport.height);
    const float x = std::ceil(std::max(frame.px(kTvMarginXDp), kTvMarginFraction * width));
    const float y = std::ceil(std::max(frame.px(kTvMarginYDp), kTvMarginFraction * height));
    frame.safe = {x, y, std::max(0.0F, width - 2.0F * x), std::max(0.0F, height - 2.0F * y)};
  } else if (frame.width_dp > 0.0F && frame.width_dp < kMinLayoutWidthDp) {
    const float shrink = frame.width_dp / kMinLayoutWidthDp;
    frame.dp *= shrink;
    frame.text *= shrink;
    frame.width_dp = kMinLayoutWidthDp;
  }
  return frame;
}

// Grows `w` around `center`: its box, and what is drawn in it.
void scale_widget(WidgetBox& w, float scale, float cx, float cy) {
  const auto grow = [&](Rect& r) {
    r = {cx + (r.x - cx) * scale, cy + (r.y - cy) * scale, r.w * scale, r.h * scale};
  };
  grow(w.rect);
  if (w.focus_rect.has_value()) {
    grow(*w.focus_rect);
  }
  w.corner_radius *= scale;
  w.border_width *= scale;
  w.icon_px *= scale;
  w.text_density *= scale;
  w.available_text_width_px *= scale;
  if (!w.label.empty()) {
    w.text_width_px = measure_text(w.text_style, w.label, w.text_density);
  }
}

bool same_color(ColorRgba a, ColorRgba b) {
  return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
}

// Recolors a widget for the white fill behind it. Orange stays, so what is on still shows.
void paint_on_light(WidgetBox& w, const UiTheme& theme) {
  w.fg_rgba = same_color(w.fg_rgba, theme.ink_secondary) ? theme.ink_on_light_secondary
                                                         : theme.ink_on_light;
  if (w.focus_bg_rgba.has_value()) {
    w.bg_rgba = *w.focus_bg_rgba;
  } else if (same_color(w.bg_rgba, theme.raised)) {
    w.bg_rgba = theme.raised_on_light;
  }
  if (same_color(w.track_rgba, theme.line)) {
    w.track_rgba = theme.raised_on_light;
  }
}

// What the focus does to the focused widget: it turns white with dark text, or the TV card grows.
// Both reach the widgets that belong to it.
void apply_focus_style(LayoutResult& result, const UiTheme& theme) {
  result.focus_outset_px = 0.0F;
  if (!result.focus_visible || result.focused_id.empty()) {
    return;
  }
  WidgetBox* focused = nullptr;
  for (WidgetBox& w : result.widgets) {
    if (w.visible && w.focusable && w.id == result.focused_id) {
      focused = &w;
      break;
    }
  }
  if (focused == nullptr) {
    return;
  }
  const float dp = density_of(result.viewport);
  result.focus_outset_px = focused->focus_ring_dp > 0.0F
                               ? focused->focus_ring_dp * dp
                               : (theme.focus_ring_gap + theme.focus_ring_width) * dp;
  const bool fill = focused->focus_fill;
  const float scale = focused->focus_scale;
  if (!fill && scale == 1.0F) {
    return;
  }
  if (fill) {
    const float pad = focused->focus_pad_dp * dp;
    focused->rect.x -= pad;
    focused->rect.w += 2.0F * pad;
    if (focused->focus_rect.has_value()) {
      focused->focus_rect->x -= pad;
      focused->focus_rect->w += 2.0F * pad;
    }
  }
  const Rect area = focused->rect;
  const float cx = focused->rect.x + focused->rect.w * 0.5F;
  const float cy = focused->rect.y + focused->rect.h * 0.5F;
  for (WidgetBox& w : result.widgets) {
    const bool is_focused = &w == focused;
    if (!is_focused && w.focus_owner != result.focused_id) {
      continue;
    }
    if (fill) {
      // A row's subtitle names its button but sits beside it, not on it.
      const float x = w.rect.x + w.rect.w * 0.5F;
      const float y = w.rect.y + w.rect.h * 0.5F;
      if (x < area.x || x > area.x + area.w || y < area.y || y > area.y + area.h) {
        continue;
      }
      paint_on_light(w, theme);
      if (is_focused) {
        w.bg_rgba = theme.ink;
      }
    } else if (w.fg_rgba.r == theme.ink_secondary.r && w.fg_rgba.a == theme.ink_secondary.a) {
      w.fg_rgba = theme.ink;
    }
    if (scale != 1.0F) {
      scale_widget(w, scale, cx, cy);
    }
  }
}

// Left and Right wrap inside a row; Up and Down go to the nearest widget of the next row.
void link_rows(LayoutResult& layout, const detail::FocusRows& rows) {
  const auto center = [&layout](const std::string& id) {
    const WidgetBox* widget = find_focusable_widget(layout, id);
    return widget != nullptr ? widget->rect.x + widget->rect.w * 0.5F : 0.0F;
  };
  const auto nearest = [&](const std::vector<std::string>& row, float x) {
    return *std::min_element(row.begin(), row.end(),
                             [&](const std::string& a, const std::string& b) {
                               return std::abs(center(a) - x) < std::abs(center(b) - x);
                             });
  };
  for (std::size_t r = 0; r < rows.size(); ++r) {
    const std::size_t n = rows[r].size();
    for (std::size_t i = 0; i < n; ++i) {
      FocusLink link{.from = rows[r][i]};
      if (n > 1U) {
        link.left = rows[r][(i + n - 1U) % n];
        link.right = rows[r][(i + 1U) % n];
      }
      if (r > 0) {
        link.up = nearest(rows[r - 1U], center(link.from));
      }
      if (r + 1U < rows.size()) {
        link.down = nearest(rows[r + 1U], center(link.from));
      }
      layout.focus_links.push_back(std::move(link));
    }
  }
}

} // namespace

namespace detail {

WidgetBox fill_box(std::string id, Rect rect, ColorRgba color, float radius) {
  WidgetBox box;
  box.id = std::move(id);
  box.rect = rect;
  box.bg_rgba = color;
  box.corner_radius = radius;
  return box;
}

WidgetBox button_box(std::string id, std::string label, Rect rect, ColorRgba fg, float radius) {
  WidgetBox box = fill_box(std::move(id), rect, {0, 0, 0, 0}, radius);
  box.accessible_label = std::move(label);
  box.fg_rgba = fg;
  box.focusable = true;
  box.touch_target = true;
  box.focus_fill = true;
  return box;
}

void mark_on(const Frame& f, WidgetBox& box) {
  box.active = true;
  box.border_rgba = f.theme.accent;
  box.border_width = f.px(f.theme.on_outline_width);
}

WidgetBox text_box(std::string id, std::string_view text, Rect rect, ColorRgba fg, TextStyle style,
                   float density, bool centered) {
  WidgetBox box = fill_box(std::move(id), rect, {0, 0, 0, 0}, 0.0F);
  box.fg_rgba = fg;
  box.text_style = style;
  box.text_density = density;
  box.center_text = centered;
  box.available_text_width_px = std::max(0.0F, rect.w);
  box.label = ellipsize(style, text, box.available_text_width_px, density);
  box.text_width_px = measure_text(style, box.label, density);
  box.passive = true;
  return box;
}

WidgetBox icon_box(std::string id, IconId icon, Rect rect, ColorRgba fg, float size) {
  WidgetBox box = fill_box(std::move(id), rect, {0, 0, 0, 0}, 0.0F);
  box.fg_rgba = fg;
  box.icon = icon;
  box.icon_px = size;
  box.passive = true;
  return box;
}

float fit_density(TextStyle style, std::string_view text, float width, float preferred,
                  float floor) {
  const float at_preferred = measure_text(style, text, preferred);
  if (at_preferred <= width || at_preferred <= 0.0F) {
    return preferred;
  }
  // A hair smaller, so rounding cannot push the text past the width again.
  return std::max(floor, preferred * 0.999F * std::max(0.0F, width) / at_preferred);
}

} // namespace detail

FormFactor form_factor(const Viewport& viewport, InputMode input_mode) noexcept {
  if (viewport.is_tv) {
    return FormFactor::Tv;
  }
  const Rect safe = safe_rect(viewport);
  const float width = safe.w / density_of(viewport);
  const float height = safe.h / density_of(viewport);
  const bool low_landscape =
      width > height && height < kBarMaxLandscapeHeightDp && width >= kBarMinLandscapeWidthDp;
  if (low_landscape || (input_mode == InputMode::Pointer && width >= kBarMinPointerWidthDp)) {
    return FormFactor::Bar;
  }
  return width >= kWideDockMinWidthDp ? FormFactor::WideDock : FormFactor::Dock;
}

bool is_drawer(UiScreen screen, const Viewport& viewport, InputMode input_mode) noexcept {
  if (!is_sheet(screen) || screen == UiScreen::FirstRun || screen == UiScreen::NoSound ||
      viewport.is_tv) {
    return false;
  }
  return input_mode == InputMode::Touch || form_factor(viewport, input_mode) == FormFactor::Dock;
}

DrawList build_draw_list(const LayoutResult& layout, const UiTheme& theme) {
  DrawList dl;
  dl.width = layout.viewport.width;
  dl.height = layout.viewport.height;
  if (!layout.overlay_visible) {
    return dl;
  }
  dl.slide_distance = kPanelSlideDp * density_of(layout.viewport);
  if (layout.visual_covered) {
    // Reaches above the top edge, so no strip of the visual shows there while it slides up.
    dl.commands.push_back(DrawRectCmd{
        .rect = {0.0F, -dl.slide_distance, static_cast<float>(dl.width),
                 static_cast<float>(dl.height) + dl.slide_distance},
        .clip_rect = std::nullopt,
        .fill_rgba = theme.solid,
        .border_rgba = {0, 0, 0, 0},
        .surface = layout.panel,
    });
  }

  for (const WidgetBox& w : layout.widgets) {
    if (!w.visible) {
      continue;
    }
    const std::size_t first = dl.commands.size();
    if (w.bg_rgba.a > 0U) {
      const bool white = w.focus_fill && layout.focus_visible && w.id == layout.focused_id;
      dl.commands.push_back(DrawRectCmd{
          .rect = white ? w.focus_rect.value_or(w.rect) : w.rect,
          .clip_rect = w.clip_rect,
          .fill_rgba = w.bg_rgba,
          .border_rgba = {0, 0, 0, 0},
          .corner_radius = w.corner_radius,
      });
    }
    if (!w.image_key.empty()) {
      dl.commands.push_back(DrawImageCmd{
          .key = w.image_key,
          .rect = w.rect,
          .clip_rect = w.clip_rect,
          .corner_radius = w.corner_radius,
          .placeholder_rgba = w.image_placeholder_rgba,
          .opacity = 1.0F,
      });
    }
    if (w.border_rgba.a > 0U && w.border_width > 0.0F) {
      dl.commands.push_back(DrawRectCmd{
          .rect = w.rect,
          .clip_rect = w.clip_rect,
          .fill_rgba = {0, 0, 0, 0},
          .border_rgba = w.border_rgba,
          .border_width = w.border_width,
          .corner_radius = w.corner_radius,
      });
    }
    if (w.track_rgba.a > 0U) {
      dl.commands.push_back(DrawRectCmd{
          .rect = w.rect,
          .clip_rect = w.clip_rect,
          .fill_rgba = {0, 0, 0, 0},
          .border_rgba = w.track_rgba,
          .border_width = w.ring_px,
          .corner_radius = w.corner_radius,
      });
    }
    if (w.arc_rgba.a > 0U) {
      dl.commands.push_back(DrawArcCmd{
          .center_x = w.rect.x + w.rect.w * 0.5F,
          .center_y = w.rect.y + w.rect.h * 0.5F,
          .radius = (std::min(w.rect.w, w.rect.h) - w.ring_px) * 0.5F,
          .stroke_width = w.ring_px,
          .sweep = AnimationTag::ChangeProgress,
          .clip_rect = w.clip_rect,
          .color_rgba = w.arc_rgba,
      });
    }

    if (layout.focus_visible && w.focusable && w.id == layout.focused_id) {
      // A card's outline hugs its picture; every other outline stands off a little.
      const float dp = layout.viewport.density_scale;
      const bool hugging = w.focus_ring_dp > 0.0F;
      const float ring_width = (hugging ? w.focus_ring_dp : theme.focus_ring_width) * dp;
      const float expand = (hugging ? 0.0F : theme.focus_ring_gap * dp) + ring_width;
      const Rect around = w.focus_rect.value_or(w.rect);
      std::optional<Rect> ring_clip = w.clip_rect;
      if (ring_clip.has_value()) {
        float x0 = ring_clip->x - expand;
        float y0 = ring_clip->y - expand;
        float x1 = ring_clip->x + ring_clip->w + expand;
        float y1 = ring_clip->y + ring_clip->h + expand;
        if (layout.library_scroll.open || layout.settings_scroll.open) {
          const Rect& bounds = layout.library_scroll.open ? layout.library_scroll.panel_rect
                                                          : layout.settings_scroll.panel_rect;
          x0 = std::max(x0, bounds.x);
          y0 = std::max(y0, bounds.y);
          x1 = std::min(x1, bounds.x + bounds.w);
          y1 = std::min(y1, bounds.y + bounds.h);
        }
        ring_clip = Rect{x0, y0, std::max(0.0F, x1 - x0), std::max(0.0F, y1 - y0)};
      }
      dl.commands.push_back(DrawRectCmd{
          .rect = {around.x - expand, around.y - expand, around.w + 2.0F * expand,
                   around.h + 2.0F * expand},
          .clip_rect = ring_clip,
          .fill_rgba = {0, 0, 0, 0},
          .border_rgba = theme.ink,
          .border_width = ring_width,
          .corner_radius = w.corner_radius + expand,
          .is_focus_ring = true,
      });
    }

    if (w.icon.has_value()) {
      const Rect icon{w.rect.x + (w.rect.w - w.icon_px) * 0.5F,
                      w.rect.y + (w.rect.h - w.icon_px) * 0.5F, w.icon_px, w.icon_px};
      if (w.outline_rgba.a > 0U) {
        // Copies pushed out in eight directions leave an even edge around the icon.
        const float d = w.outline_px;
        const float s = d * 0.7071F;
        for (const auto& [dx, dy] : std::initializer_list<std::pair<float, float>>{{-d, 0.0F},
                                                                                   {d, 0.0F},
                                                                                   {0.0F, -d},
                                                                                   {0.0F, d},
                                                                                   {-s, -s},
                                                                                   {s, -s},
                                                                                   {-s, s},
                                                                                   {s, s}}) {
          dl.commands.push_back(DrawIconCmd{.icon = *w.icon,
                                            .rect = {icon.x + dx, icon.y + dy, icon.w, icon.h},
                                            .clip_rect = w.clip_rect,
                                            .tint_rgba = w.outline_rgba});
        }
      }
      dl.commands.push_back(DrawIconCmd{
          .icon = *w.icon, .rect = icon, .clip_rect = w.clip_rect, .tint_rgba = w.fg_rgba});
    }

    if (!w.label.empty()) {
      const float h_pad = std::max(0.0F, (w.rect.w - w.available_text_width_px) * 0.5F);
      const float tx = w.center_text
                           ? w.rect.x + std::max(h_pad, (w.rect.w - w.text_width_px) * 0.5F)
                           : w.rect.x + h_pad;
      const float ty = w.rect.y + (w.rect.h - line_height(w.text_style, w.text_density)) * 0.5F;
      dl.commands.push_back(DrawTextCmd{
          .text = w.label,
          .x = tx,
          .y = ty,
          .max_width = w.available_text_width_px,
          .clip_rect = w.clip_rect,
          .color_rgba = w.fg_rgba,
          .style = w.text_style,
          .density = w.text_density,
      });
    }

    for (std::size_t i = first; i < dl.commands.size(); ++i) {
      std::visit([&w](auto& cmd) { cmd.surface = w.surface; }, dl.commands[i]);
    }
  }

  return dl;
}

namespace {

// Draws what is on its way out around the panel of the open screen, below what floats over it. An
// open `drawer` is below every other one, which fade on it, and so never let the visual through.
void add_leaving(DrawList& list, const UiState& state, bool drawer) {
  if (!state.has_leaving()) {
    return;
  }
  const std::size_t open = panel_surface(state.screen);
  const std::size_t above = drawer ? panel_surface(UiScreen::Controls) + 1U : open;
  std::vector<DrawCmd> commands;
  const auto add = [&](std::size_t from, std::size_t to) {
    for (std::size_t surface = from; surface < to; ++surface) {
      if (const auto& leaving = state.leaving[surface]) {
        commands.insert(commands.end(), leaving->begin(), leaving->end());
      }
    }
  };
  auto rest = list.commands.begin();
  if (open != kStill) {
    rest = std::find_if(rest, list.commands.end(),
                        [open](const DrawCmd& command) { return surface_of(command) != open; });
  }
  add(0, above);
  std::move(list.commands.begin(), rest, std::back_inserter(commands));
  add(above, kSurfaceCount);
  std::move(rest, list.commands.end(), std::back_inserter(commands));
  list.commands = std::move(commands);
}

// How far every drawer in the list slides, and pulled controls: all that shows of it. Its panel is
// its first command.
void measure_drawers(DrawList& list, const UiState& state, const Viewport& viewport,
                     InputMode input_mode) {
  const bool drawer_open = is_drawer(state.screen, viewport, input_mode);
  for (const DrawCmd& command : list.commands) {
    const Surface surface = surface_of(command);
    if (surface >= kUiScreenCount || list.drawers[surface] > 0.0F) {
      continue;
    }
    const auto screen = static_cast<UiScreen>(surface);
    const bool replaced = drawer_open && screen != state.screen;
    if (const auto* panel = std::get_if<DrawRectCmd>(&command);
        panel != nullptr && !replaced &&
        (is_drawer(screen, viewport, input_mode) ||
         (screen == UiScreen::Controls && state.controls_pulled))) {
      list.drawers[surface] = std::max(0.0F, static_cast<float>(list.height) - panel->rect.y);
    }
  }
}

} // namespace

LayoutResult compute_layout(const UiState& state, const Viewport& viewport, InputMode input_mode,
                            const UiTheme& theme) {
  LayoutResult result;
  result.viewport = viewport;
  result.input_mode = input_mode;
  result.language = state.language;
  result.overlay_visible = state.has_content();
  result.focus_visible = input_mode == InputMode::DPad || state.focus_visible;

  if (!result.overlay_visible || viewport.width == 0 || viewport.height == 0) {
    result.draw_list = build_draw_list(result, theme);
    return result;
  }

  result.visual_covered = covers_visual(state.screen, viewport);
  detail::Frame frame = frame_for(result, state, theme);
  detail::FocusRows rows;
  Rect message_area = frame.safe;
  float message_bottom = frame.safe.y + frame.safe.h - frame.px(viewport.is_tv ? 8.0F : 20.0F);
  bool message_on_sheet = false;
  if (state.screen == UiScreen::Controls) {
    message_bottom = detail::layout_controls(frame, rows) - frame.px(12.0F);
    result.initial_focus_id = "next";
  } else if (is_sheet(state.screen)) {
    const Rect sheet = detail::layout_sheet(frame, rows);
    if (sheet.x > frame.safe.x + frame.px(1.0F)) {
      message_area = {frame.safe.x, frame.safe.y,
                      std::max(0.0F, sheet.x - frame.px(12.0F) - frame.safe.x), frame.safe.h};
    } else if (const float bottom = sheet.y - frame.px(12.0F);
               bottom - detail::message_height(frame) >= frame.safe.y) {
      message_bottom = bottom;
    } else { // No room above: over the bottom of the sheet.
      message_on_sheet = true;
    }
  } else if (state.start_hint) {
    detail::layout_start_hint(frame);
  }
  result.panel = panel_surface(state.screen);
  for (WidgetBox& w : result.widgets) {
    w.surface = result.panel;
  }
  detail::layout_performance(frame);
  detail::layout_heart(frame, message_bottom);
  if (state.message != UiMessage::None) {
    const std::size_t first = result.widgets.size();
    detail::layout_message(frame, message_area, message_bottom, message_on_sheet, rows);
    for (std::size_t i = first; i < result.widgets.size(); ++i) {
      result.widgets[i].surface = message_surface(state.screen);
    }
  }
  link_rows(result, rows);

  if (!state.focused_id.empty() && find_focusable_widget(result, state.focused_id) != nullptr) {
    result.focused_id = state.focused_id;
  } else {
    result.focused_id = result.initial_focus_id;
  }

  apply_focus_style(result, theme);

  if (input_mode == InputMode::Pointer) {
    for (WidgetBox& w : result.widgets) {
      // A white button has no lighter shade.
      if (!w.passive && w.focusable && w.id == state.hovered_id && w.bg_rgba.a < 255U) {
        w.bg_rgba = theme.hover;
      }
    }
    detail::layout_tooltip(frame);
  }

  result.draw_list = build_draw_list(result, theme);
  add_leaving(result.draw_list, state, is_drawer(state.screen, viewport, input_mode));
  measure_drawers(result.draw_list, state, viewport, input_mode);
  return result;
}

std::string apply_dpad_sequence(const LayoutResult& layout, std::string initial_focus,
                                std::span<const DPadKey> keys) {
  std::string current = std::move(initial_focus);
  if (current.empty() || find_focusable_widget(layout, current) == nullptr) {
    for (const WidgetBox& w : layout.widgets) {
      if (w.visible && w.focusable) {
        current = w.id;
        break;
      }
    }
  }
  if (current.empty()) {
    return "";
  }

  for (const DPadKey key : keys) {
    const FocusLink* link = find_link(layout, current);
    if (link == nullptr) {
      continue;
    }
    std::string_view next_id;
    switch (key) {
    case DPadKey::Up:
      next_id = link->up;
      break;
    case DPadKey::Down:
      next_id = link->down;
      break;
    case DPadKey::Left:
      next_id = link->left;
      break;
    case DPadKey::Right:
      next_id = link->right;
      break;
    case DPadKey::Ok:
      next_id = {};
      break;
    case DPadKey::Back:
      if (library_card_index(current).has_value() || library_filter_for_chip(current).has_value() ||
          current == "library_restore_all") {
        next_id = "close";
      }
      break;
    }
    if (!next_id.empty() && find_focusable_widget(layout, next_id) != nullptr) {
      current = std::string(next_id);
    }
  }
  return current;
}

} // namespace spectrae::ui
