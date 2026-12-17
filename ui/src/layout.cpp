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
                   bool focusable, bool touch_target, bool active, bool center_text,
                   TextStyle text_style, float density, float h_pad, float radius) {
  WidgetBox box;
  box.id = std::move(id);
  box.label = std::move(label);
  box.rect = rect;
  box.fg_rgba = fg;
  box.bg_rgba = bg;
  box.focusable = focusable;
  box.touch_target = touch_target;
  box.visible = true;
  box.active = active;
  box.center_text = center_text;
  box.text_style = text_style;
  box.text_density = density;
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
  if (layout.visual_covered) {
    dl.commands.push_back(DrawRectCmd{
        .rect = {0.0F, 0.0F, static_cast<float>(dl.width), static_cast<float>(dl.height)},
        .clip_rect = std::nullopt,
        .fill_rgba = theme.solid,
        .border_rgba = {0, 0, 0, 0},
    });
  }

  for (const WidgetBox& w : layout.widgets) {
    if (!w.visible) {
      continue;
    }
    dl.commands.push_back(DrawRectCmd{
        .rect = w.rect,
        .clip_rect = w.clip_rect,
        .fill_rgba = w.bg_rgba,
        .border_rgba = {0, 0, 0, 0},
        .corner_radius = w.corner_radius,
    });

    if (layout.focus_visible && w.focusable && w.id == layout.focused_id) {
      const float ring_width = theme.focus_ring_width * layout.viewport.density_scale;
      const float expand = theme.focus_ring_gap * layout.viewport.density_scale + ring_width;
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
      dl.commands.push_back(DrawRectCmd{
          .rect = {w.rect.x - expand, w.rect.y - expand, w.rect.w + 2.0F * expand,
                   w.rect.h + 2.0F * expand},
          .clip_rect = ring_clip,
          .fill_rgba = {0, 0, 0, 0},
          .border_rgba = theme.ink,
          .border_width = ring_width,
          .corner_radius = w.corner_radius + expand,
          .is_focus_ring = true,
      });
    }

    if (!w.label.empty()) {
      const float h_pad = std::max(4.0F, (w.rect.w - w.available_text_width_px) * 0.5F);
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
  }

  return dl;
}

namespace {

// Sizes every part of the overlay shares, in viewport pixels.
struct Metrics {
  bool is_portrait = false;
  float density = 1.0F;
  float text_px = 1.0F; // text_density()
  TextStyle title_style = TextStyle::Name;
  TextStyle label_style = TextStyle::Label;
  TextStyle info_style = TextStyle::Caption;
  float safe_x = 0.0F;
  float safe_y = 0.0F;
  float safe_w = 0.0F;
  float safe_bottom = 0.0F;
  float row_h = 0.0F;
  float gap = 0.0F;
  float pill_pad = 0.0F;
  float radius = 0.0F;

  // Boxes around short fixed labels grow with the text; names and other free text are cut to fit.
  [[nodiscard]] float width_for(TextStyle style, std::string_view text, float min_w) const {
    return std::max(min_w, std::ceil(measure_text(style, text, text_px) + 2.0F * pill_pad));
  }
  [[nodiscard]] std::string cut(TextStyle style, std::string_view text, float box_w,
                                float pad) const {
    return ellipsize(style, text, std::max(0.0F, box_w - 2.0F * pad), text_px);
  }
};

Metrics metrics_for(const Viewport& viewport, const UiTheme& theme) {
  Metrics m;
  m.is_portrait = viewport.width < viewport.height;
  m.density = viewport.density_scale;
  m.text_px = text_density(viewport);
  m.title_style = viewport.is_tv ? TextStyle::TvRowTitle : TextStyle::Name;
  m.label_style = viewport.is_tv ? TextStyle::TvButton : TextStyle::Label;
  m.info_style = viewport.is_tv ? TextStyle::TvCardName : TextStyle::Caption;
  const float w = static_cast<float>(viewport.width);
  const float h = static_cast<float>(viewport.height);

  // TV safe area requires every visible widget strictly inside [0.05*W, 0.95*W] x [0.05*H, 0.95*H].
  const float margin_x =
      viewport.is_tv ? std::max(120.0F, 0.06F * w) : (m.is_portrait ? 48.0F : 24.0F);
  const float margin_y =
      viewport.is_tv ? std::max(72.0F, 0.065F * h) : (m.is_portrait ? 48.0F : 24.0F);
  m.safe_x = margin_x;
  m.safe_w = w - 2.0F * margin_x;
  m.safe_y = margin_y;
  m.safe_bottom = h - margin_y;

  m.row_h = std::max(m.is_portrait ? 72.0F : (viewport.is_tv ? 64.0F : 44.0F),
                     line_height(m.title_style, m.text_px));
  m.gap = m.is_portrait ? 16.0F : (viewport.is_tv ? 16.0F : 12.0F);
  m.pill_pad = m.is_portrait ? 20.0F : (viewport.is_tv ? 16.0F : 12.0F);
  m.radius = m.density * (viewport.is_tv  ? theme.radius_tv
                          : m.is_portrait ? theme.radius_dock
                                          : theme.radius_bar);
  return m;
}

std::string_view tier_label(core::PresetTier tier) {
  switch (tier) {
  case core::PresetTier::TvSafe:
    return "TV-SAFE";
  case core::PresetTier::DesktopOnly:
    return "DESKTOP";
  case core::PresetTier::Blocked:
    return "BLOCKED";
  }
  return "";
}

// The HUD. Returns the top of its dock.
float layout_controls(LayoutResult& result, const UiState& state, const Metrics& m,
                      const UiTheme& theme) {
  const Viewport& viewport = result.viewport;
  const InputMode input_mode = result.input_mode;
  const auto [is_portrait, density, text_px, title_style, label_style, info_style, safe_x, safe_y,
              safe_w, safe_bottom, row_h, gap, pill_pad, radius] = m;

  const std::string tier_text =
      state.visual_id.empty() ? "CURATED" : std::string(tier_label(state.tier));
  const std::string perf_text = format_perf_label(state.fps, state.internal_scale);
  const bool has_engine_toggle = state.can_switch_style;
  const std::string engine_btn_label =
      state.style == core::VisualStyle::Spectrum ? "ENGINE: NATIVE" : "ENGINE: MILKDROP";
  const float touch_min = (input_mode == InputMode::Touch) ? (48.0F * density) : 0.0F;

  // The fixed labels of the top rows give up extra text size that their row has no room for.
  Metrics bar = m;
  const auto brand_width = [&] {
    return bar.width_for(label_style, "SPECTRAE", is_portrait || viewport.is_tv ? 210.0F : 140.0F);
  };
  const auto tier_width = [&] {
    return bar.width_for(info_style, tier_text,
                         is_portrait ? 190.0F : (viewport.is_tv ? 200.0F : 130.0F));
  };
  const auto perf_width = [&] {
    // Sized for the widest numbers, so the top bar does not shift while they change.
    const float min_w = bar.width_for(info_style, "888 FPS | 8.88x",
                                      is_portrait ? 300.0F : (viewport.is_tv ? 310.0F : 210.0F));
    return bar.width_for(info_style, perf_text, min_w);
  };
  const auto engine_width = [&] {
    return std::max(bar.width_for(label_style, engine_btn_label,
                                  is_portrait ? 460.0F : (viewport.is_tv ? 420.0F : 340.0F)),
                    touch_min);
  };
  const float audio_w = is_portrait ? safe_w : (viewport.is_tv ? 480.0F : 340.0F);
  const auto top_rows_fit = [&] {
    const float status_row = brand_width() + tier_width() + perf_width() + 2.0F * gap +
                             (is_portrait ? 0.0F : audio_w + gap);
    return status_row <= safe_w && (!has_engine_toggle || engine_width() <= safe_w);
  };
  while (bar.text_px > density && !top_rows_fit()) {
    bar.text_px = std::max(density, bar.text_px - 0.05F * density);
  }

  // Top Bar: Row 1 (Brand + Tier + Audio Source + Perf)
  const float brand_w = brand_width();
  const float tier_w = tier_width();
  const float perf_w = perf_width();

  result.widgets.push_back(make_box("brand_title", "SPECTRAE", {safe_x, safe_y, brand_w, row_h},
                                    theme.ink, theme.pane, false, false, false, true, label_style,
                                    bar.text_px, pill_pad, radius));

  const float perf_x = safe_x + safe_w - perf_w;
  const float tier_x = perf_x - gap - tier_w;

  result.widgets.push_back(make_box("tier_badge", tier_text, {tier_x, safe_y, tier_w, row_h},
                                    theme.ink, theme.pane, false, false, false, true, info_style,
                                    bar.text_px, pill_pad, radius));

  if (!is_portrait) {
    const float audio_x = tier_x - gap - audio_w;
    result.widgets.push_back(
        make_box("audio_source", m.cut(info_style, state.audio_source_label, audio_w, pill_pad),
                 {audio_x, safe_y, audio_w, row_h}, theme.ink_secondary, theme.pane, false, false,
                 false, true, info_style, text_px, pill_pad, radius));
  }

  result.widgets.push_back(make_box("perf_pill", perf_text, {perf_x, safe_y, perf_w, row_h},
                                    theme.ink_secondary, theme.pane, false, false, false, true,
                                    info_style, bar.text_px, pill_pad, radius));

  // Top Bar: Row 2 (Preset Title + optional Engine Toggle on landscape, plus Portrait rows)
  float cur_y = safe_y + row_h + gap;
  const std::string preset_label = "PRESET: " + (state.title.empty() ? "(none)" : state.title);

  float title_w = safe_w;
  if (!is_portrait) {
    const float action_h = std::max(row_h, touch_min);
    float engine_w = 0.0F;
    if (has_engine_toggle) {
      engine_w = std::min(engine_width(), safe_w);
    }
    const float right_used = has_engine_toggle ? (engine_w + gap) : 0.0F;
    title_w = std::max(0.0F, std::min(viewport.is_tv ? 1080.0F : 780.0F, safe_w - right_used));
    result.widgets.push_back(make_box("preset_title",
                                      m.cut(title_style, preset_label, title_w, pill_pad),
                                      {safe_x, cur_y, title_w, row_h}, theme.ink, theme.pane, false,
                                      false, false, false, title_style, text_px, pill_pad, radius));
    if (has_engine_toggle) {
      const float engine_x = safe_x + safe_w - engine_w;
      result.widgets.push_back(make_box(
          "engine_toggle", engine_btn_label, {engine_x, cur_y, engine_w, action_h}, theme.ink,
          theme.pane, true, true, false, true, label_style, bar.text_px, pill_pad, radius));
    }
    cur_y += std::max(row_h, action_h) + gap;
  } else {
    result.widgets.push_back(make_box("preset_title",
                                      m.cut(title_style, preset_label, title_w, pill_pad),
                                      {safe_x, cur_y, title_w, row_h}, theme.ink, theme.pane, false,
                                      false, false, false, title_style, text_px, pill_pad, radius));
    cur_y += row_h + gap;
    result.widgets.push_back(
        make_box("audio_source", m.cut(info_style, state.audio_source_label, safe_w, pill_pad),
                 {safe_x, cur_y, safe_w, row_h}, theme.ink_secondary, theme.pane, false, false,
                 false, false, info_style, text_px, pill_pad, radius));
    cur_y += row_h + gap;
  }

  // Optional fallback / status warning banner.
  if (!state.audio_status_banner.empty()) {
    const float banner_w = is_portrait ? safe_w : title_w;
    result.widgets.push_back(
        make_box("audio_banner", m.cut(info_style, state.audio_status_banner, banner_w, pill_pad),
                 {safe_x, cur_y, banner_w, row_h}, theme.ink, theme.pane, false, false, true, false,
                 info_style, text_px, pill_pad, radius));
    cur_y += row_h + gap;
  }

  if (is_portrait && has_engine_toggle) {
    const float action_h = std::max(row_h, 48.0F * viewport.density_scale);
    const float engine_w = std::min(safe_w, engine_width());
    result.widgets.push_back(
        make_box("engine_toggle", engine_btn_label, {safe_x, cur_y, engine_w, action_h}, theme.ink,
                 theme.pane, true, true, false, true, label_style, bar.text_px, pill_pad, radius));
  }

  // Bottom Transport Dock
  const float dock_pad = is_portrait ? 20.0F : (viewport.is_tv ? 20.0F : 16.0F);
  const float btn_gap = is_portrait ? 16.0F : (viewport.is_tv ? 16.0F : 12.0F);
  const float btn_h = std::max(is_portrait ? 150.0F : (viewport.is_tv ? 84.0F : 52.0F),
                               line_height(label_style, text_px));
  const float dock_h =
      is_portrait ? (2.0F * dock_pad + 2.0F * btn_h + btn_gap) : (2.0F * dock_pad + btn_h);
  const float dock_y = safe_bottom - dock_h;

  result.widgets.push_back(make_box("transport_dock", "", {safe_x, dock_y, safe_w, dock_h},
                                    theme.ink, theme.pane, false, false, false, true, label_style,
                                    text_px, dock_pad, radius));

  struct BtnDef {
    std::string id;
    std::string label;
    bool active;
  };
  const std::string stay_label = state.locked ? "LOCKED"
                                 : state.seconds_left
                                     ? "AUTO " + countdown_text(*state.seconds_left)
                                     : "AUTO";
  const std::array<BtnDef, 6> buttons{{
      {"prev", "< PREV", false},
      {"play_pause_lock", stay_label, state.locked},
      {"next", "NEXT >", false},
      {"favorite", state.liked ? "FAV [ON]" : "FAV", state.liked},
      {"ban", "BAN", false},
      {"presets_drawer", "PRESETS", false},
  }};

  constexpr std::size_t kStayButton = 1;
  constexpr std::size_t kLikeButton = 3;
  constexpr std::size_t kHideButton = 4;
  const float inner_w = safe_w - 2.0F * dock_pad;
  const std::size_t cols = is_portrait ? 3U : 6U;
  const float btn_w =
      (inner_w - static_cast<float>(cols - 1U) * btn_gap) / static_cast<float>(cols);

  // Buttons do not grow with the system's font size, so their labels grow only as far as they fit.
  constexpr float kBtnTextPad = 10.0F;
  // The countdown counts at its widest, so the labels keep their size while it runs.
  float longest_label = measure_text(label_style, "AUTO 88 min", density);
  for (const BtnDef& button : buttons) {
    longest_label = std::max(longest_label, measure_text(label_style, button.label, density));
  }
  const float btn_text_px = std::max(
      density, std::min(text_px, density * 0.999F * (btn_w - 2.0F * kBtnTextPad) / longest_label));

  for (std::size_t i = 0; i < buttons.size(); ++i) {
    const std::size_t row = is_portrait ? (i / 3U) : 0U;
    const std::size_t col = is_portrait ? (i % 3U) : i;
    const float bx = safe_x + dock_pad + static_cast<float>(col) * (btn_w + btn_gap);
    const float by = dock_y + dock_pad + static_cast<float>(row) * (btn_h + btn_gap);
    const bool active = buttons[i].active;
    const bool enabled = state.visual_actions_enabled() ||
                         (i != kStayButton && i != kLikeButton && i != kHideButton);
    const ColorRgba fg = active ? theme.ink_on_light : enabled ? theme.ink : theme.ink_secondary;
    result.widgets.push_back(make_box(buttons[i].id, buttons[i].label, {bx, by, btn_w, btn_h}, fg,
                                      active ? theme.ink : theme.raised, true, true, active, true,
                                      label_style, btn_text_px, kBtnTextPad, radius));
  }

  // Build connected D-pad Focus Graph covering 100% of focusable widgets.
  const std::string engine_target = has_engine_toggle ? "engine_toggle" : "";
  const std::string top_action_target = state.message == UiMessage::Hidden ? "undo" : engine_target;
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
      link.up = top_action_target;
      result.focus_links.push_back(std::move(link));
    }
  }

  if (has_engine_toggle) {
    FocusLink link;
    link.from = "engine_toggle";
    link.down = "presets_drawer";
    link.up = "presets_drawer";
    link.left = "prev";
    result.focus_links.push_back(std::move(link));
  }
  if (state.message == UiMessage::Hidden) {
    result.focus_links.push_back(FocusLink{.from = "undo", .up = engine_target, .down = "next"});
  }

  result.initial_focus_id = "prev";
  return dock_y;
}

std::string_view sheet_title(UiScreen screen) {
  switch (screen) {
  case UiScreen::None:
  case UiScreen::Controls:
    break;
  case UiScreen::Library:
    return "PRESET LIST";
  case UiScreen::Mood:
    return "WHAT PLAYS NEXT";
  case UiScreen::More:
    return "MORE";
  case UiScreen::Settings:
    return "SETTINGS";
  case UiScreen::FirstRun:
    return "SPECTRAE";
  case UiScreen::NoSound:
    return "NO SOUND YET";
  case UiScreen::SoundSource:
    return "LISTENING TO";
  case UiScreen::About:
    return "ABOUT";
  }
  return "";
}

// The panel of an open sheet: a title, a close button, and the list for the library. The other
// sheets have no content yet (#89 to #92).
void layout_sheet(LayoutResult& result, const UiState& state, const Metrics& m,
                  const UiTheme& theme) {
  const Viewport& viewport = result.viewport;
  const auto [is_portrait, density, text_px, title_style, label_style, info_style, safe_x, safe_y,
              safe_w, safe_bottom, row_h, gap, pill_pad, radius] = m;
  const std::vector<VisualItem> no_items;
  const std::vector<VisualItem>& items =
      state.screen == UiScreen::Library ? state.visuals : no_items;
  const float drawer_pad = is_portrait ? 20.0F : (viewport.is_tv ? 20.0F : 16.0F);
  const float drawer_w = is_portrait      ? safe_w
                         : viewport.is_tv ? 580.0F
                                          : std::min(420.0F * density, safe_w * 0.5F);
  const float drawer_x = safe_x + safe_w - drawer_w;
  const float drawer_top = safe_y;
  const float drawer_bottom = safe_bottom;
  const float item_h = std::max(is_portrait ? 150.0F : (viewport.is_tv ? 76.0F : 52.0F),
                                line_height(label_style, text_px));
  const float item_gap = is_portrait ? 16.0F : (viewport.is_tv ? 12.0F : 10.0F);
  const float header_h = std::max({is_portrait ? 64.0F : (viewport.is_tv ? 52.0F : 40.0F),
                                   line_height(label_style, text_px),
                                   result.input_mode == InputMode::Touch ? 48.0F * density : 0.0F});
  const float stride = item_h + item_gap;
  std::vector<std::string> drawer_ids;

  const std::size_t total_items = items.size();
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
  const float max_scroll = (overflows && list_h > 0.0F) ? std::max(0.0F, content_h - list_h) : 0.0F;
  const float raw_scroll =
      std::isfinite(state.drawer_scroll_offset) ? state.drawer_scroll_offset : 0.0F;
  const float scroll_offset = std::clamp(raw_scroll, 0.0F, max_scroll);

  const float scrollbar_w = is_portrait ? 12.0F : (viewport.is_tv ? 10.0F : 8.0F);
  const float scrollbar_gap = is_portrait ? 12.0F : (viewport.is_tv ? 10.0F : 8.0F);
  const float item_x = drawer_x + drawer_pad;
  const float item_w = std::max(0.0F, drawer_w - 2.0F * drawer_pad -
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
    result.widgets.push_back(make_box("preset_drawer", "", drawer_rect, theme.ink, theme.solid,
                                      false, false, false, false, label_style, text_px, drawer_pad,
                                      theme.radius_panel * density));
    const float header_pad_y = std::min(drawer_pad, std::max(0.0F, (drawer_h - header_h) * 0.5F));
    const float clamped_header_h =
        std::min(header_h, std::max(0.0F, drawer_h - 2.0F * header_pad_y));
    if (clamped_header_h > 0.0F) {
      const float close_w = m.width_for(label_style, "CLOSE", 48.0F * density);
      const float title_w = std::max(0.0F, drawer_w - 2.0F * drawer_pad - close_w - item_gap);
      WidgetBox header_box = make_box(
          "drawer_header", std::string(sheet_title(state.screen)),
          {drawer_x + drawer_pad, drawer_y + header_pad_y, title_w, clamped_header_h}, theme.ink,
          {0, 0, 0, 0}, false, false, false, false, label_style, text_px, 8.0F, 0.0F);
      if (drawer_h < 2.0F * drawer_pad + header_h) {
        header_box.clip_rect = drawer_rect;
      }
      WidgetBox close_box = make_box("close", "CLOSE",
                                     {drawer_x + drawer_w - drawer_pad - close_w,
                                      drawer_y + header_pad_y, close_w, clamped_header_h},
                                     theme.ink, theme.raised, true, true, false, true, label_style,
                                     text_px, pill_pad, radius);
      close_box.clip_rect = header_box.clip_rect;
      result.widgets.push_back(std::move(header_box));
      result.widgets.push_back(std::move(close_box));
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
      const bool is_current = (items[i].id == state.visual_id);
      const ColorRgba bg = is_current ? theme.accent : theme.raised;
      const ColorRgba fg = is_current ? theme.ink_on_accent : theme.ink;
      WidgetBox item_box =
          make_box(item_id, m.cut(label_style, items[i].title, item_w, 12.0F),
                   {item_x, item_y, item_w, item_h}, fg, bg, true, true, is_current, false,
                   label_style, text_px, 12.0F, theme.radius_card * density);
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
        make_box("drawer_scrollbar_track", "", {track_x, track_y, scrollbar_w, track_h}, theme.ink,
                 theme.raised, false, false, false, false, label_style, text_px, 0.0F, sb_radius));

    const float visible_ratio = std::clamp(list_h / content_h, 0.0F, 1.0F);
    const float min_thumb_h =
        std::min(track_h, std::max(24.0F * viewport.density_scale, scrollbar_w * 3.0F));
    const float thumb_h = std::clamp(track_h * visible_ratio, min_thumb_h, track_h);
    const float scroll_frac =
        max_scroll > 0.0F ? std::clamp(scroll_offset / max_scroll, 0.0F, 1.0F) : 0.0F;
    const float thumb_y = track_y + (track_h - thumb_h) * scroll_frac;
    result.widgets.push_back(make_box(
        "drawer_scrollbar_thumb", "", {track_x, thumb_y, scrollbar_w, thumb_h}, theme.ink_on_light,
        theme.ink, false, false, true, false, label_style, text_px, 0.0F, sb_radius));
  }

  for (std::size_t i = 0; i < drawer_ids.size(); ++i) {
    result.focus_links.push_back(
        FocusLink{.from = drawer_ids[i],
                  .up = i > 0 ? drawer_ids[i - 1U] : "close",
                  .down = i + 1U < drawer_ids.size() ? drawer_ids[i + 1U] : "",
                  .left = "close"});
  }
  const std::string first_row = drawer_ids.empty() ? "" : drawer_ids.front();
  result.focus_links.push_back(FocusLink{.from = "close", .down = first_row});
  result.initial_focus_id = first_row.empty() ? "close" : first_row;
}

// One message centered above `bottom`, with its Undo button.
void layout_message(LayoutResult& result, const UiState& state, const Metrics& m,
                    const UiTheme& theme, float bottom) {
  const bool undo = state.message == UiMessage::Hidden;
  const std::string_view text = message_text(state.message, result.input_mode);
  const float h = std::max(m.row_h, 52.0F * m.density);
  const float radius = theme.radius_panel * m.density;
  const float undo_w = undo ? m.width_for(m.label_style, "UNDO", 48.0F * m.density) : 0.0F;
  const float text_w =
      std::min(m.width_for(m.label_style, text, 0.0F), std::max(0.0F, m.safe_w - undo_w));
  const float x = m.safe_x + (m.safe_w - text_w - undo_w) * 0.5F;
  const float y = bottom - m.gap - h;
  result.widgets.push_back(make_box("message", m.cut(m.label_style, text, text_w, m.pill_pad),
                                    {x, y, text_w, h}, theme.ink, theme.pane, false, false, false,
                                    true, m.label_style, m.text_px, m.pill_pad, radius));
  if (undo) {
    result.widgets.push_back(make_box("undo", "UNDO", {x + text_w, y, undo_w, h}, theme.accent_text,
                                      theme.pane, true, true, false, true, m.label_style, m.text_px,
                                      m.pill_pad, radius));
    if (state.screen == UiScreen::None) {
      result.initial_focus_id = "undo";
    }
  }
}

} // namespace

LayoutResult compute_layout(const UiState& state, const Viewport& viewport, InputMode input_mode,
                            const UiTheme& theme) {
  LayoutResult result;
  result.viewport = viewport;
  result.input_mode = input_mode;
  result.overlay_visible = state.has_content();
  result.focus_visible = input_mode == InputMode::DPad || state.focus_visible;

  if (!result.overlay_visible || viewport.width == 0 || viewport.height == 0) {
    result.draw_list = build_draw_list(result, theme);
    return result;
  }

  result.visual_covered = covers_visual(state.screen, viewport);
  const Metrics m = metrics_for(viewport, theme);
  float message_bottom = m.safe_bottom + m.gap;
  if (state.screen == UiScreen::Controls) {
    message_bottom = layout_controls(result, state, m, theme);
  } else if (is_sheet(state.screen)) {
    layout_sheet(result, state, m, theme);
  }
  if (state.message != UiMessage::None) {
    layout_message(result, state, m, theme, message_bottom);
  }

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
