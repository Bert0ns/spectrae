#include "ui/layout.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string>
#include <string_view>

namespace spectrae::ui {
namespace {

std::string format_perf_label(float fps, float internal_scale) {
  char buf[48];
  const int rounded_fps = static_cast<int>(std::lround(fps));
  std::snprintf(buf, sizeof(buf), "%d FPS | %.2fx", rounded_fps,
                static_cast<double>(internal_scale));
  return std::string(buf);
}

WidgetBox make_box(std::string id, std::string label, Rect rect, ColorRgba fg, ColorRgba bg,
                   ColorRgba border, bool focusable, bool touch_target, bool active,
                   bool center_text, TextStyle text_style, float density, float h_pad,
                   float radius) {
  WidgetBox box;
  box.id = std::move(id);
  box.label = std::move(label);
  box.rect = rect;
  box.fg_rgba = fg;
  box.bg_rgba = bg;
  box.border_rgba = border;
  box.focusable = focusable;
  box.touch_target = touch_target;
  box.visible = true;
  box.active = active;
  box.center_text = center_text;
  box.text_style = text_style;
  box.corner_radius = radius;
  box.text_width_px = measure_text(text_style, box.label, density);
  box.available_text_width_px = std::max(0.0F, rect.w - 2.0F * h_pad);
  return box;
}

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

} // namespace

DrawList build_draw_list(const LayoutResult& layout, const UiTheme& theme) {
  DrawList dl;
  dl.width = layout.viewport.width;
  dl.height = layout.viewport.height;
  if (!layout.overlay_visible) {
    return dl;
  }

  for (const WidgetBox& w : layout.widgets) {
    if (!w.visible) {
      continue;
    }
    const float border_w = w.border_rgba.a == 0                    ? 0.0F
                           : layout.viewport.density_scale >= 2.0F ? theme.border_width_hidpi
                                                                   : theme.border_width;
    dl.rects.push_back(DrawRectCmd{
        .rect = w.rect,
        .clip_rect = w.clip_rect,
        .fill_rgba = w.bg_rgba,
        .border_rgba = w.border_rgba,
        .border_width = border_w,
        .corner_radius = w.corner_radius,
        .is_focus_ring = false,
    });

    if (layout.input_mode == InputMode::DPad && w.focusable && w.id == layout.focused_id) {
      const float expand = std::max(4.0F, 3.0F * layout.viewport.density_scale);
      std::optional<Rect> ring_clip = w.clip_rect;
      if (ring_clip.has_value()) {
        float x0 = ring_clip->x - expand;
        float y0 = ring_clip->y - expand;
        float x1 = ring_clip->x + ring_clip->w + expand;
        float y1 = ring_clip->y + ring_clip->h + expand;
        if (layout.drawer_scroll.open) {
          const Rect& bounds = layout.drawer_scroll.drawer_rect;
          x0 = std::max(x0, bounds.x);
          y0 = std::max(y0, bounds.y);
          x1 = std::min(x1, bounds.x + bounds.w);
          y1 = std::min(y1, bounds.y + bounds.h);
        }
        ring_clip = Rect{x0, y0, std::max(0.0F, x1 - x0), std::max(0.0F, y1 - y0)};
      }
      dl.rects.push_back(DrawRectCmd{
          .rect = {w.rect.x - expand, w.rect.y - expand, w.rect.w + 2.0F * expand,
                   w.rect.h + 2.0F * expand},
          .clip_rect = ring_clip,
          .fill_rgba = {0, 0, 0, 0},
          .border_rgba = theme.focus_ring,
          .border_width = std::max(theme.focus_ring_min_width,
                                   theme.focus_ring_width * layout.viewport.density_scale),
          .corner_radius = w.corner_radius + expand,
          .is_focus_ring = true,
      });
    }

    if (!w.label.empty()) {
      const float density = layout.viewport.density_scale;
      const float h_pad = std::max(4.0F, (w.rect.w - w.available_text_width_px) * 0.5F);
      const float tx = w.center_text
                           ? w.rect.x + std::max(h_pad, (w.rect.w - w.text_width_px) * 0.5F)
                           : w.rect.x + h_pad;
      const float ty = w.rect.y + (w.rect.h - line_height(w.text_style, density)) * 0.5F;
      dl.texts.push_back(DrawTextCmd{
          .text = w.label,
          .x = tx,
          .y = ty,
          .max_width = w.available_text_width_px,
          .clip_rect = w.clip_rect,
          .color_rgba = w.fg_rgba,
          .style = w.text_style,
          .density = density,
      });
    }
  }

  return dl;
}

LayoutResult compute_layout(const UiState& state, const Viewport& viewport, InputMode input_mode,
                            const UiTheme& theme) {
  LayoutResult result;
  result.viewport = viewport;
  result.input_mode = input_mode;
  result.overlay_visible = state.overlay_visible;

  if (!state.overlay_visible || viewport.width == 0 || viewport.height == 0) {
    result.draw_list = build_draw_list(result, theme);
    return result;
  }

  const bool is_portrait = viewport.width < viewport.height;
  const float density = viewport.density_scale;
  const TextStyle title_style = viewport.is_tv ? TextStyle::TvRowTitle : TextStyle::Name;
  const TextStyle label_style = viewport.is_tv ? TextStyle::TvButton : TextStyle::Label;
  const TextStyle info_style = viewport.is_tv ? TextStyle::TvCardName : TextStyle::Caption;
  const float w = static_cast<float>(viewport.width);
  const float h = static_cast<float>(viewport.height);

  // TV safe area requires every visible widget strictly inside [0.05*W, 0.95*W] x [0.05*H, 0.95*H].
  const float margin_x =
      viewport.is_tv ? std::max(120.0F, 0.06F * w) : (is_portrait ? 48.0F : 24.0F);
  const float margin_y =
      viewport.is_tv ? std::max(72.0F, 0.065F * h) : (is_portrait ? 48.0F : 24.0F);
  const float safe_x = margin_x;
  const float safe_w = w - 2.0F * margin_x;
  const float safe_y = margin_y;
  const float safe_bottom = h - margin_y;

  const float row_h = std::max(is_portrait ? 72.0F : (viewport.is_tv ? 64.0F : 44.0F),
                               line_height(title_style, density));
  const float gap = is_portrait ? 16.0F : (viewport.is_tv ? 16.0F : 12.0F);
  const float pill_pad = is_portrait ? 20.0F : (viewport.is_tv ? 16.0F : 12.0F);
  const float radius = is_portrait      ? theme.corner_radius_portrait
                       : viewport.is_tv ? theme.corner_radius_tv
                                        : theme.corner_radius_desktop;

  // Boxes around short fixed labels grow with the text; names and other free text are cut to fit.
  const auto width_for = [&](TextStyle style, std::string_view text, float min_w) {
    return std::max(min_w, std::ceil(measure_text(style, text, density) + 2.0F * pill_pad));
  };
  const auto cut = [&](TextStyle style, std::string_view text, float box_w, float pad) {
    return ellipsize(style, text, std::max(0.0F, box_w - 2.0F * pad), density);
  };

  // Top Bar: Row 1 (Brand + Tier + Audio Source + Perf)
  const std::string tier_text = state.preset_tier.empty() ? "CURATED" : state.preset_tier;
  const std::string perf_text = format_perf_label(state.fps, state.internal_scale);
  const float brand_w =
      width_for(label_style, "SPECTRAE", is_portrait || viewport.is_tv ? 210.0F : 140.0F);
  const float tier_w =
      width_for(info_style, tier_text, is_portrait ? 190.0F : (viewport.is_tv ? 200.0F : 130.0F));
  // Sized for the widest numbers, so the top bar does not shift while they change.
  const float perf_min_w = width_for(info_style, "888 FPS | 8.88x",
                                     is_portrait ? 300.0F : (viewport.is_tv ? 310.0F : 210.0F));
  const float perf_w = width_for(info_style, perf_text, perf_min_w);

  result.widgets.push_back(make_box("brand_title", "SPECTRAE", {safe_x, safe_y, brand_w, row_h},
                                    theme.dark_text, theme.accent_primary, theme.accent_primary,
                                    false, false, true, true, label_style, density, pill_pad,
                                    radius));

  const float perf_x = safe_x + safe_w - perf_w;
  const float tier_x = perf_x - gap - tier_w;

  result.widgets.push_back(make_box("tier_badge", tier_text, {tier_x, safe_y, tier_w, row_h},
                                    theme.text_primary, theme.card_bg, theme.card_border, false,
                                    false, false, true, info_style, density, pill_pad, radius));

  if (!is_portrait) {
    const float audio_w = viewport.is_tv ? 480.0F : 340.0F;
    const float audio_x = tier_x - gap - audio_w;
    result.widgets.push_back(make_box(
        "audio_source", cut(info_style, state.audio_source_label, audio_w, pill_pad),
        {audio_x, safe_y, audio_w, row_h}, theme.text_secondary, theme.card_bg, theme.card_border,
        false, false, false, true, info_style, density, pill_pad, radius));
  }

  result.widgets.push_back(make_box("perf_pill", perf_text, {perf_x, safe_y, perf_w, row_h},
                                    theme.text_secondary, theme.card_bg, theme.card_border, false,
                                    false, false, true, info_style, density, pill_pad, radius));

  // Top Bar: Row 2 (Preset Title + Pin Toggle + optional Engine Toggle on landscape, plus Portrait
  // rows)
  float cur_y = safe_y + row_h + gap;
  const bool has_engine_toggle = !state.engine_label.empty();
  const std::string engine_btn_label = has_engine_toggle ? ("ENGINE: " + state.engine_label) : "";
  const std::string pin_label = state.overlay_pinned ? "PINNED" : "PIN";
  const ColorRgba pin_bg = state.overlay_pinned ? theme.accent_primary : theme.card_bg;
  const ColorRgba pin_fg = state.overlay_pinned ? theme.dark_text : theme.text_primary;
  const ColorRgba pin_border = state.overlay_pinned ? theme.accent_primary : theme.card_border;
  const float touch_min =
      (input_mode == InputMode::Touch) ? (48.0F * viewport.density_scale) : 0.0F;

  float title_w = safe_w;
  if (!is_portrait) {
    const float pin_w =
        std::max(width_for(label_style, "PINNED", viewport.is_tv ? 180.0F : 120.0F), touch_min);
    const float action_h = std::max(row_h, touch_min);
    const float pin_x = safe_x + safe_w - pin_w;
    float engine_w = 0.0F;
    if (has_engine_toggle) {
      const float desired_engine_w = std::max(
          width_for(label_style, engine_btn_label, viewport.is_tv ? 420.0F : 340.0F), touch_min);
      engine_w = std::min(desired_engine_w, std::max(0.0F, safe_w - pin_w - gap));
    }
    const float right_used = pin_w + gap + (has_engine_toggle ? (engine_w + gap) : 0.0F);
    title_w = std::max(0.0F, std::min(viewport.is_tv ? 1080.0F : 780.0F, safe_w - right_used));
    const std::string preset_label =
        state.preset_name.empty() ? "PRESET: (none)" : ("PRESET: " + state.preset_name);
    result.widgets.push_back(make_box(
        "preset_title", cut(title_style, preset_label, title_w, pill_pad),
        {safe_x, cur_y, title_w, row_h}, theme.text_primary, theme.panel_bg, theme.card_border,
        false, false, false, false, title_style, density, pill_pad, radius));
    if (has_engine_toggle) {
      const float engine_x = pin_x - gap - engine_w;
      result.widgets.push_back(make_box("engine_toggle", engine_btn_label,
                                        {engine_x, cur_y, engine_w, action_h}, theme.text_primary,
                                        theme.card_bg, theme.accent_primary, true, true, false,
                                        true, label_style, density, pill_pad, radius));
    }
    result.widgets.push_back(make_box("pin_overlay", pin_label, {pin_x, cur_y, pin_w, action_h},
                                      pin_fg, pin_bg, pin_border, true, true, state.overlay_pinned,
                                      true, label_style, density, pill_pad, radius));
    cur_y += std::max(row_h, action_h) + gap;
  } else {
    const std::string preset_label =
        state.preset_name.empty() ? "PRESET: (none)" : ("PRESET: " + state.preset_name);
    result.widgets.push_back(make_box(
        "preset_title", cut(title_style, preset_label, safe_w, pill_pad),
        {safe_x, cur_y, safe_w, row_h}, theme.text_primary, theme.panel_bg, theme.card_border,
        false, false, false, false, title_style, density, pill_pad, radius));
    cur_y += row_h + gap;
    result.widgets.push_back(make_box(
        "audio_source", cut(info_style, state.audio_source_label, safe_w, pill_pad),
        {safe_x, cur_y, safe_w, row_h}, theme.text_secondary, theme.card_bg, theme.card_border,
        false, false, false, false, info_style, density, pill_pad, radius));
    cur_y += row_h + gap;
  }

  // Optional fallback / status warning banner.
  if (!state.audio_status_banner.empty()) {
    const float banner_w = is_portrait ? safe_w : title_w;
    result.widgets.push_back(make_box(
        "audio_banner", cut(info_style, state.audio_status_banner, banner_w, pill_pad),
        {safe_x, cur_y, banner_w, row_h}, theme.dark_text, theme.accent_warning,
        theme.accent_warning, false, false, true, false, info_style, density, pill_pad, radius));
    cur_y += row_h + gap;
  }

  if (is_portrait) {
    const float action_h = std::max(row_h, 48.0F * viewport.density_scale);
    const float pin_w =
        std::min(safe_w, std::max(width_for(label_style, "PINNED", 220.0F), action_h));
    const float pin_x = safe_x + safe_w - pin_w;
    if (has_engine_toggle) {
      const float engine_w = std::min(std::max(0.0F, safe_w - pin_w - gap),
                                      width_for(label_style, engine_btn_label, 460.0F));
      result.widgets.push_back(make_box("engine_toggle", engine_btn_label,
                                        {safe_x, cur_y, engine_w, action_h}, theme.text_primary,
                                        theme.card_bg, theme.accent_primary, true, true, false,
                                        true, label_style, density, pill_pad, radius));
    }
    result.widgets.push_back(make_box("pin_overlay", pin_label, {pin_x, cur_y, pin_w, action_h},
                                      pin_fg, pin_bg, pin_border, true, true, state.overlay_pinned,
                                      true, label_style, density, pill_pad, radius));
    cur_y += action_h + gap;
  }
  const float top_bar_bottom = cur_y - gap;

  // Bottom Transport Dock
  const float dock_pad = is_portrait ? 20.0F : (viewport.is_tv ? 20.0F : 16.0F);
  const float btn_gap = is_portrait ? 16.0F : (viewport.is_tv ? 16.0F : 12.0F);
  const float btn_h = std::max(is_portrait ? 150.0F : (viewport.is_tv ? 84.0F : 52.0F),
                               line_height(label_style, density));
  const float dock_h =
      is_portrait ? (2.0F * dock_pad + 2.0F * btn_h + btn_gap) : (2.0F * dock_pad + btn_h);
  const float dock_y = safe_bottom - dock_h;

  result.widgets.push_back(make_box("transport_dock", "", {safe_x, dock_y, safe_w, dock_h},
                                    theme.text_primary, theme.panel_bg, theme.card_border, false,
                                    false, false, true, label_style, density, dock_pad, radius));

  struct BtnDef {
    std::string id;
    std::string label;
    bool active;
    ColorRgba active_bg;
    ColorRgba active_fg;
  };
  const std::array<BtnDef, 6> buttons{{
      {"prev", "< PREV", false, theme.accent_primary, theme.dark_text},
      {"play_pause_lock", state.is_locked ? "LOCKED" : "AUTO", state.is_locked,
       theme.accent_warning, theme.dark_text},
      {"next", "NEXT >", false, theme.accent_primary, theme.dark_text},
      {"favorite", state.is_favorite ? "FAV [ON]" : "FAV", state.is_favorite, theme.accent_favorite,
       theme.dark_text},
      {"ban", "BAN", false, theme.danger_bg, theme.text_primary},
      {"presets_drawer", state.preset_drawer_open ? "HIDE LIST" : "PRESETS",
       state.preset_drawer_open, theme.accent_primary, theme.dark_text},
  }};

  const float inner_w = safe_w - 2.0F * dock_pad;
  const std::size_t cols = is_portrait ? 3U : 6U;
  const float btn_w =
      (inner_w - static_cast<float>(cols - 1U) * btn_gap) / static_cast<float>(cols);

  for (std::size_t i = 0; i < buttons.size(); ++i) {
    const std::size_t row = is_portrait ? (i / 3U) : 0U;
    const std::size_t col = is_portrait ? (i % 3U) : i;
    const float bx = safe_x + dock_pad + static_cast<float>(col) * (btn_w + btn_gap);
    const float by = dock_y + dock_pad + static_cast<float>(row) * (btn_h + btn_gap);
    const ColorRgba bg = buttons[i].active
                             ? buttons[i].active_bg
                             : (buttons[i].id == "ban" ? theme.danger_bg : theme.card_bg);
    const ColorRgba fg = buttons[i].active ? buttons[i].active_fg : theme.text_primary;
    const ColorRgba border =
        buttons[i].active ? bg : (buttons[i].id == "ban" ? theme.danger_border : theme.card_border);
    result.widgets.push_back(make_box(buttons[i].id, buttons[i].label, {bx, by, btn_w, btn_h}, fg,
                                      bg, border, true, true, buttons[i].active, true, label_style,
                                      density, 10.0F, radius));
  }

  // Optional Preset Drawer (scrollable when list overflows available vertical space)
  std::vector<std::string> drawer_ids;
  if (state.preset_drawer_open) {
    const float drawer_pad = is_portrait ? 20.0F : (viewport.is_tv ? 20.0F : 16.0F);
    const float drawer_w = is_portrait ? safe_w : (viewport.is_tv ? 580.0F : 420.0F);
    const float drawer_x = safe_x + safe_w - drawer_w;
    const float drawer_top = top_bar_bottom + gap;
    const float drawer_bottom = dock_y - gap;
    const float item_h = std::max(is_portrait ? 150.0F : (viewport.is_tv ? 76.0F : 52.0F),
                                  line_height(label_style, density));
    const float item_gap = is_portrait ? 16.0F : (viewport.is_tv ? 12.0F : 10.0F);
    const float header_h = std::max(is_portrait ? 64.0F : (viewport.is_tv ? 52.0F : 40.0F),
                                    line_height(label_style, density));
    const float stride = item_h + item_gap;

    const std::size_t total_items = state.drawer_presets.size();
    const float content_h = total_items > 0 ? (static_cast<float>(total_items) * item_h +
                                               static_cast<float>(total_items - 1U) * item_gap)
                                            : 0.0F;
    const float max_drawer_h = std::max(0.0F, drawer_bottom - drawer_top);
    const float max_list_h = std::max(0.0F, max_drawer_h - 2.0F * drawer_pad - header_h - item_gap);
    const float list_h = std::min(content_h, max_list_h);
    const bool overflows = content_h > max_list_h;
    const bool show_scrollbar = overflows && list_h > 0.0F && content_h > 0.0F;
    const float drawer_h =
        overflows ? max_drawer_h
                  : std::min(max_drawer_h, 2.0F * drawer_pad + header_h +
                                               (total_items > 0 ? (item_gap + list_h) : 0.0F));
    const float drawer_y = drawer_bottom - drawer_h;
    const float max_scroll =
        (overflows && list_h > 0.0F) ? std::max(0.0F, content_h - list_h) : 0.0F;
    const float raw_scroll =
        std::isfinite(state.drawer_scroll_offset) ? state.drawer_scroll_offset : 0.0F;
    const float scroll_offset = std::clamp(raw_scroll, 0.0F, max_scroll);

    const float scrollbar_w = is_portrait ? 12.0F : (viewport.is_tv ? 10.0F : 8.0F);
    const float scrollbar_gap = is_portrait ? 12.0F : (viewport.is_tv ? 10.0F : 8.0F);
    const float item_x = drawer_x + drawer_pad;
    const float item_w =
        std::max(0.0F, drawer_w - 2.0F * drawer_pad -
                           (show_scrollbar ? (scrollbar_w + scrollbar_gap) : 0.0F));
    const float list_y =
        list_h > 0.0F ? (drawer_y + drawer_pad + header_h + item_gap) : (drawer_y + drawer_h);
    const Rect drawer_rect{drawer_x, drawer_y, drawer_w, drawer_h};
    const Rect list_rect{item_x, list_y, item_w, list_h};

    result.drawer_scroll = DrawerScrollInfo{
        .open = true,
        .drawer_rect = drawer_rect,
        .list_rect = list_rect,
        .content_height = content_h,
        .scroll_offset = scroll_offset,
        .max_scroll = max_scroll,
        .item_stride = stride,
    };

    if (drawer_h > 0.0F) {
      result.widgets.push_back(make_box("preset_drawer", "", drawer_rect, theme.text_primary,
                                        theme.panel_bg, theme.card_border, false, false, false,
                                        false, label_style, density, drawer_pad, radius));
      const float header_pad_y = std::min(drawer_pad, std::max(0.0F, (drawer_h - header_h) * 0.5F));
      const float clamped_header_h =
          std::min(header_h, std::max(0.0F, drawer_h - 2.0F * header_pad_y));
      if (clamped_header_h > 0.0F) {
        WidgetBox header_box = make_box("drawer_header", "PRESET LIST",
                                        {drawer_x + drawer_pad, drawer_y + header_pad_y,
                                         drawer_w - 2.0F * drawer_pad, clamped_header_h},
                                        theme.accent_primary, theme.panel_bg, {0, 0, 0, 0}, false,
                                        false, false, false, label_style, density, 8.0F, radius);
        if (drawer_h < 2.0F * drawer_pad + header_h) {
          header_box.clip_rect = drawer_rect;
        }
        result.widgets.push_back(std::move(header_box));
      }
    }

    if (total_items > 0 && list_h > 0.0F && stride > 0.0F) {
      const std::size_t first_idx =
          static_cast<std::size_t>(std::max(0.0F, std::floor(scroll_offset / stride)));
      for (std::size_t i = first_idx; i < total_items; ++i) {
        const float item_y = list_y + static_cast<float>(i) * stride - scroll_offset;
        if (item_y >= list_y + list_h) {
          break;
        }
        if (item_y + item_h <= list_y) {
          continue;
        }
        std::string item_id = "drawer_item_" + std::to_string(i);
        const bool is_current = (state.drawer_presets[i] == state.preset_name);
        const ColorRgba bg = is_current ? theme.accent_primary : theme.card_bg;
        const ColorRgba fg = is_current ? theme.dark_text : theme.text_primary;
        const ColorRgba border = is_current ? theme.accent_primary : theme.card_border;
        WidgetBox item_box =
            make_box(item_id, cut(label_style, state.drawer_presets[i], item_w, 12.0F),
                     {item_x, item_y, item_w, item_h}, fg, bg, border, true, true, is_current,
                     false, label_style, density, 12.0F, radius);
        item_box.clip_rect = list_rect;
        result.widgets.push_back(std::move(item_box));
        drawer_ids.push_back(std::move(item_id));
      }
    }

    if (show_scrollbar) {
      const float track_x = drawer_x + drawer_w - drawer_pad - scrollbar_w;
      const float track_y = list_y;
      const float track_h = list_h;
      const float sb_radius = scrollbar_w * 0.5F;
      result.widgets.push_back(
          make_box("drawer_scrollbar_track", "", {track_x, track_y, scrollbar_w, track_h},
                   theme.text_secondary, theme.card_bg, {0, 0, 0, 0}, false, false, false, false,
                   label_style, density, 0.0F, sb_radius));

      const float visible_ratio = std::clamp(list_h / content_h, 0.0F, 1.0F);
      const float min_thumb_h =
          std::min(track_h, std::max(24.0F * viewport.density_scale, scrollbar_w * 3.0F));
      const float thumb_h = std::clamp(track_h * visible_ratio, min_thumb_h, track_h);
      const float scroll_frac =
          max_scroll > 0.0F ? std::clamp(scroll_offset / max_scroll, 0.0F, 1.0F) : 0.0F;
      const float thumb_y = track_y + (track_h - thumb_h) * scroll_frac;
      result.widgets.push_back(make_box("drawer_scrollbar_thumb", "",
                                        {track_x, thumb_y, scrollbar_w, thumb_h}, theme.dark_text,
                                        theme.accent_primary, {0, 0, 0, 0}, false, false, true,
                                        false, label_style, density, 0.0F, sb_radius));
    }
  }

  // Build connected D-pad Focus Graph covering 100% of focusable widgets.
  const std::string top_action_target = has_engine_toggle ? "engine_toggle" : "pin_overlay";
  if (is_portrait) {
    for (std::size_t i = 0; i < buttons.size(); ++i) {
      const std::size_t row = i / 3U;
      const std::size_t col = i % 3U;
      const std::size_t left_idx = row * 3U + ((col + 2U) % 3U);
      const std::size_t right_idx = row * 3U + ((col + 1U) % 3U);
      const std::size_t other_row_idx = (1U - row) * 3U + col;
      FocusLink link;
      link.from = buttons[i].id;
      link.left = buttons[left_idx].id;
      link.right = buttons[right_idx].id;
      if (row == 1U) {
        link.up = buttons[other_row_idx].id;
      } else if (!drawer_ids.empty()) {
        link.up = drawer_ids.back();
      } else {
        link.up = top_action_target;
      }
      link.down = buttons[other_row_idx].id;
      result.focus_links.push_back(std::move(link));
    }
  } else {
    for (std::size_t i = 0; i < buttons.size(); ++i) {
      const std::size_t left_idx = (i + buttons.size() - 1U) % buttons.size();
      const std::size_t right_idx = (i + 1U) % buttons.size();
      FocusLink link;
      link.from = buttons[i].id;
      link.left = buttons[left_idx].id;
      link.right = buttons[right_idx].id;
      if (!drawer_ids.empty()) {
        link.up = drawer_ids.back();
      } else {
        link.up = top_action_target;
      }
      result.focus_links.push_back(std::move(link));
    }
  }

  for (std::size_t i = 0; i < drawer_ids.size(); ++i) {
    FocusLink link;
    link.from = drawer_ids[i];
    if (i > 0) {
      link.up = drawer_ids[i - 1U];
    } else {
      link.up = "pin_overlay";
    }
    link.down = (i + 1U < drawer_ids.size()) ? drawer_ids[i + 1U] : "presets_drawer";
    link.left = "presets_drawer";
    result.focus_links.push_back(std::move(link));
  }

  {
    FocusLink pin_link;
    pin_link.from = "pin_overlay";
    pin_link.down = !drawer_ids.empty() ? drawer_ids.front() : "presets_drawer";
    pin_link.up = "presets_drawer";
    pin_link.left = has_engine_toggle ? "engine_toggle" : "prev";
    result.focus_links.push_back(std::move(pin_link));
  }

  if (has_engine_toggle) {
    FocusLink link;
    link.from = "engine_toggle";
    link.down = !drawer_ids.empty() ? drawer_ids.front() : "presets_drawer";
    link.up = "presets_drawer";
    link.left = "prev";
    link.right = "pin_overlay";
    result.focus_links.push_back(std::move(link));
  }

  result.initial_focus_id = "prev";
  if (!state.focused_id.empty() && find_focusable_widget(result, state.focused_id) != nullptr) {
    result.focused_id = state.focused_id;
  } else {
    result.focused_id = result.initial_focus_id;
  }

  result.draw_list = build_draw_list(result, theme);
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
      if (!link->left.empty() && current.rfind("drawer_item_", 0) == 0) {
        next_id = link->left;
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
