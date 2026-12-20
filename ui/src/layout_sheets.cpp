#include "layout_parts.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The sheets that replace the controls.
namespace spectrae::ui::detail {
namespace {

std::string_view sheet_title(UiScreen screen) {
  switch (screen) {
  case UiScreen::None:
  case UiScreen::Controls:
    break;
  case UiScreen::Library:
    return "Library";
  case UiScreen::Mood:
    return "What plays next";
  case UiScreen::More:
    return "More";
  case UiScreen::Settings:
    return "Settings";
  case UiScreen::FirstRun:
    return "Spectrae";
  case UiScreen::NoSound:
    return "No sound yet";
  case UiScreen::SoundSource:
    return "Listening to";
  case UiScreen::About:
    return "About";
  }
  return "";
}

// Where a sheet may go: all of it for the tall ones, its bottom for the short ones.
Rect sheet_area(const Frame& f) {
  const UiScreen screen = f.state.screen;
  if (screen == UiScreen::FirstRun) {
    return f.safe;
  }
  if (f.form == FormFactor::Tv) {
    if (screen == UiScreen::Library) {
      return f.safe;
    }
    const float width = std::min(f.px(440.0F), f.safe.w);
    return {f.safe.x + f.safe.w - width, f.safe.y, width, f.safe.h};
  }
  if (f.form == FormFactor::Dock) {
    return f.safe;
  }
  // A panel on the right, with the visual running beside it.
  const bool phone_landscape = f.form == FormFactor::Bar && !f.pointer();
  const float margin = f.px(phone_landscape ? 12.0F : 16.0F);
  const float widest = f.form == FormFactor::WideDock ? 400.0F : 440.0F;
  const float width = std::min(f.px(widest), f.safe.w * 0.5F);
  return {f.safe.x + f.safe.w - margin - width, f.safe.y + margin, width,
          std::max(0.0F, f.safe.h - 2.0F * margin)};
}

TextStyle header_style(const Frame& f) {
  if (f.form == FormFactor::Tv) {
    return TextStyle::TvRowTitle;
  }
  const UiScreen screen = f.state.screen;
  return screen == UiScreen::Library || screen == UiScreen::Settings ? TextStyle::Title
                                                                     : TextStyle::SheetTitle;
}

void add_sheet_chrome(Frame& f, Rect sheet, float pad, float header_h, float gap,
                      TextStyle title_style) {
  const bool full_screen = covers_visual(f.state.screen, f.result.viewport);
  f.add(fill_box("preset_drawer", sheet, f.theme.solid,
                 full_screen ? 0.0F : f.px(f.theme.radius_panel)));
  const float pad_y = std::min(pad, std::max(0.0F, (sheet.h - header_h) * 0.5F));
  const float row_h = std::min(header_h, std::max(0.0F, sheet.h - 2.0F * pad_y));
  if (row_h <= 0.0F) {
    return;
  }
  const float close = f.px(48.0F);
  const float close_x = sheet.x + sheet.w - pad - close;
  const Rect title_rect{sheet.x + pad, sheet.y + pad_y,
                        std::max(0.0F, close_x - gap - sheet.x - pad), row_h};
  // A fixed title is never cut: larger text grows it only as far as it fits.
  WidgetBox title =
      text_box("drawer_header", sheet_title(f.state.screen), title_rect, f.theme.ink, title_style,
               fit_density(title_style, sheet_title(f.state.screen), title_rect.w, f.text,
                           std::min(f.dp, f.text)));
  title.passive = false; // Rows scrolled under it must not take its click.
  WidgetBox button = button_box("close", "Close", {close_x, sheet.y + pad_y, close, row_h},
                                f.theme.ink, close * 0.5F);
  button.bg_rgba = f.theme.raised;
  button.icon = IconId::Close;
  button.icon_px = f.px(24.0F);
  if (sheet.h < 2.0F * pad + header_h) {
    title.clip_rect = sheet;
    button.clip_rect = sheet;
  }
  f.add(std::move(title));
  f.add(std::move(button));
}

// A full-width button centered on one line of text.
WidgetBox sheet_button(const Frame& f, std::string id, std::string_view label, Rect rect,
                       TextStyle style, ColorRgba fg, ColorRgba bg, float text_pad_x, float radius,
                       bool selected) {
  const float avail = std::max(0.0F, rect.w - 2.0F * text_pad_x);
  const float density = fit_density(style, label, avail, f.text, std::min(f.dp, f.text) * 0.65F);
  WidgetBox box = text_box(std::move(id), label, rect, fg, style, density, true);
  box.available_text_width_px = avail;
  box.label = ellipsize(style, label, avail, density);
  box.text_width_px = measure_text(style, box.label, density);
  box.bg_rgba = bg;
  box.corner_radius = radius;
  box.passive = false;
  box.focusable = true;
  box.touch_target = true;
  box.active = selected;
  return box;
}

Rect layout_mood_sheet(Frame& f, FocusRows& rows) {
  const UiState& state = f.state;
  const bool tv = f.form == FormFactor::Tv;
  const Rect area = sheet_area(f);
  const bool compact_y = area.h < f.px(390.0F);
  const float pad = f.px(compact_y ? 14.0F : 16.0F);
  const float gap = f.px(compact_y ? 10.0F : 12.0F);
  const float card_gap = f.px(10.0F);
  const TextStyle title_style = header_style(f);
  const TextStyle btn_style = tv ? TextStyle::TvButton : TextStyle::Label;
  const TextStyle pill_style = tv ? TextStyle::TvCardName : TextStyle::Label;
  const TextStyle pace_label_style = tv ? TextStyle::TvCardName : TextStyle::Label;
  const float header_h = std::max(f.px(48.0F), f.line(title_style));
  const float btn_h = std::max(f.px(48.0F), f.line(btn_style) + f.px(16.0F));
  const float inner_w = std::max(0.0F, area.w - 2.0F * pad);
  constexpr std::string_view kPacePrompt = "Change visual every";
  const float pace_label_density =
      fit_density(pace_label_style, kPacePrompt, inner_w, f.text, std::min(f.dp, f.text) * 0.75F);
  const float pace_label_h = line_height(pace_label_style, pace_label_density);
  const float pace_label_gap = f.px(8.0F);
  const float card_w = std::max(f.px(48.0F), (inner_w - 2.0F * card_gap) / 3.0F);
  const float fixed_h =
      2.0F * pad + header_h + gap + gap + btn_h + gap + pace_label_h + pace_label_gap + btn_h;
  const float max_card_h = std::max(f.px(56.0F), area.h - fixed_h);
  const float card_h = std::clamp(card_w, f.px(56.0F), max_card_h);
  const float height = std::min(area.h, fixed_h + card_h);
  const Rect sheet{area.x, area.y + area.h - height, area.w, height};

  f.result.drawer_scroll = DrawerScrollInfo{.open = true, .drawer_rect = sheet};
  add_sheet_chrome(f, sheet, pad, header_h, card_gap, title_style);

  const float item_x = sheet.x + pad;
  const float card_y = sheet.y + pad + header_h + gap;
  const float radius_card = f.px(f.theme.radius_card);

  struct MoodCardSpec {
    std::string_view id;
    std::string_view pill_id;
    std::string_view label_id;
    std::string_view label;
    core::PlaybackPool pool;
  };
  constexpr std::array<MoodCardSpec, 3> kMoodCards{{
      {"mood_calm", "mood_calm_pill", "mood_calm_label", "Calm", core::PlaybackPool::Calm},
      {"mood_flow", "mood_flow_pill", "mood_flow_label", "Flow", core::PlaybackPool::Flow},
      {"mood_wild", "mood_wild_pill", "mood_wild_label", "Wild", core::PlaybackPool::Wild},
  }};

  const float pill_inset = f.px(8.0F);
  const float pill_pad_x = f.px(10.0F);
  const float pill_pad_y = f.px(4.0F);
  const float max_pill_w = std::max(0.0F, card_w - 2.0F * pill_inset);

  for (std::size_t i = 0; i < kMoodCards.size(); ++i) {
    const MoodCardSpec& spec = kMoodCards[i];
    const Rect card_rect{item_x + static_cast<float>(i) * (card_w + card_gap), card_y, card_w,
                         card_h};
    const bool selected = state.pool == spec.pool;
    WidgetBox card = button_box(std::string(spec.id), std::string(spec.label), card_rect,
                                f.theme.ink, radius_card);
    card.image_key = state.mood_thumbnails[i];
    if (selected) {
      card.border_rgba = f.theme.accent;
      card.border_width = f.px(3.0F);
      card.active = true;
    }
    f.add(std::move(card));

    const float pill_density =
        fit_density(pill_style, spec.label, std::max(0.0F, max_pill_w - 2.0F * pill_pad_x), f.text,
                    std::min(f.dp, f.text) * 0.65F);
    const float pill_text_w = std::ceil(measure_text(pill_style, spec.label, pill_density));
    const float pill_w = std::min(max_pill_w, pill_text_w + 2.0F * pill_pad_x);
    const float pill_h = std::min(std::max(0.0F, card_h - 2.0F * pill_inset),
                                  line_height(pill_style, pill_density) + 2.0F * pill_pad_y);
    const Rect pill_rect{card_rect.x + pill_inset, card_rect.y + card_rect.h - pill_inset - pill_h,
                         pill_w, pill_h};
    WidgetBox pill = fill_box(std::string(spec.pill_id), pill_rect, f.theme.pane, pill_h * 0.5F);
    pill.passive = true;
    f.add(std::move(pill));
    f.add(text_box(std::string(spec.label_id), spec.label, pill_rect, f.theme.ink, pill_style,
                   pill_density, true));
  }

  const float pool_y = card_y + card_h + gap;
  const float pool_w = std::max(f.px(48.0F), (inner_w - card_gap) * 0.5F);
  struct PoolButtonSpec {
    std::string_view id;
    std::string_view label;
    core::PlaybackPool pool;
  };
  constexpr std::array<PoolButtonSpec, 2> kPoolButtons{{
      {"pool_everything", "Everything", core::PlaybackPool::Everything},
      {"pool_liked", "Liked", core::PlaybackPool::Liked},
  }};
  for (std::size_t i = 0; i < kPoolButtons.size(); ++i) {
    const PoolButtonSpec& spec = kPoolButtons[i];
    const bool selected = state.pool == spec.pool;
    f.add(
        sheet_button(f, std::string(spec.id), spec.label,
                     {item_x + static_cast<float>(i) * (pool_w + card_gap), pool_y, pool_w, btn_h},
                     btn_style, selected ? f.theme.ink_on_light : f.theme.ink,
                     selected ? f.theme.ink : f.theme.raised, f.px(8.0F), radius_card, selected));
  }

  const float pace_label_y = pool_y + btn_h + gap;
  f.add(text_box("pace_label", kPacePrompt, {item_x, pace_label_y, inner_w, pace_label_h},
                 f.theme.ink, pace_label_style, pace_label_density));

  const float pace_y = pace_label_y + pace_label_h + pace_label_gap;
  f.add(fill_box("pace_track", {item_x, pace_y, inner_w, btn_h}, f.theme.raised, radius_card));

  struct PaceSpec {
    std::string_view id;
    std::string_view label;
    int seconds;
  };
  constexpr std::array<PaceSpec, 4> kPaces{{
      {"pace_10", "10 s", 10},
      {"pace_20", "20 s", 20},
      {"pace_60", "1 min", 60},
      {"pace_300", "5 min", 300},
  }};
  const float seg_w = inner_w * 0.25F;
  for (std::size_t i = 0; i < kPaces.size(); ++i) {
    const PaceSpec& spec = kPaces[i];
    const bool selected = state.interval_seconds == spec.seconds;
    f.add(sheet_button(f, std::string(spec.id), spec.label,
                       {item_x + static_cast<float>(i) * seg_w, pace_y, seg_w, btn_h}, btn_style,
                       selected ? f.theme.ink_on_light : f.theme.ink,
                       selected ? f.theme.ink : ColorRgba{0, 0, 0, 0}, f.px(4.0F), radius_card,
                       selected));
  }

  rows = {
      {"close"},
      {"mood_calm", "mood_flow", "mood_wild"},
      {"pool_everything", "pool_liked"},
      {"pace_10", "pace_20", "pace_60", "pace_300"},
  };
  f.result.initial_focus_id = "mood_calm";
  return sheet;
}

Rect layout_more_sheet(Frame& f, FocusRows& rows) {
  const UiState& state = f.state;
  const bool tv = f.form == FormFactor::Tv;
  const Rect area = sheet_area(f);
  const float pad = f.px(16.0F);
  const float row_gap = f.px(10.0F);
  const TextStyle title_style = header_style(f);
  const TextStyle row_title_style = tv ? TextStyle::TvButton : TextStyle::Body;
  const TextStyle row_sub_style = tv ? TextStyle::TvCardName : TextStyle::Secondary;
  const float header_h = std::max(f.px(48.0F), f.line(title_style));

  struct MoreRowSpec {
    std::string_view id;
    IconId icon;
    std::string_view title;
    std::string_view subtitle;
    bool enabled;
  };
  const std::array<MoreRowSpec, 3> specs{{
      {"more_hide", IconId::Hide, "Never show this again", "You can bring it back from Settings",
       state.visual_actions_enabled()},
      {"more_settings", IconId::Settings, "Settings", "Sound, pace, your visuals", true},
      {"more_close", IconId::Close, "Close", "Back to the visual", true},
  }};

  const float inner_w = std::max(0.0F, area.w - 2.0F * pad);
  const float row_pad_x = f.px(16.0F);
  const float row_pad_y = f.px(10.0F);
  const float icon_px = f.px(24.0F);
  const float icon_gap = f.px(14.0F);
  const float text_w = std::max(0.0F, inner_w - 2.0F * row_pad_x - icon_px - icon_gap);
  const float min_density = std::min(f.dp, f.text) * 0.65F;

  struct MeasuredRow {
    float title_density = 1.0F;
    float sub_density = 1.0F;
    float title_h = 0.0F;
    float sub_h = 0.0F;
    float height = 0.0F;
  };
  std::array<MeasuredRow, 3> measured{};
  float rows_total_h = 0.0F;
  for (std::size_t i = 0; i < specs.size(); ++i) {
    MeasuredRow& m = measured[i];
    m.title_density = fit_density(row_title_style, specs[i].title, text_w, f.text, min_density);
    m.sub_density = fit_density(row_sub_style, specs[i].subtitle, text_w, f.text, min_density);
    m.title_h = line_height(row_title_style, m.title_density);
    m.sub_h = line_height(row_sub_style, m.sub_density);
    m.height = std::max(f.px(64.0F), m.title_h + m.sub_h + 2.0F * row_pad_y);
    rows_total_h += m.height;
  }
  rows_total_h += static_cast<float>(specs.size() - 1U) * row_gap;

  const float height = std::min(area.h, 2.0F * pad + header_h + row_gap + rows_total_h);
  const Rect sheet{area.x, area.y + area.h - height, area.w, height};
  f.result.drawer_scroll = DrawerScrollInfo{.open = true, .drawer_rect = sheet};
  add_sheet_chrome(f, sheet, pad, header_h, row_gap, title_style);

  const float item_x = sheet.x + pad;
  const float text_x = item_x + row_pad_x + icon_px + icon_gap;
  const float radius_card = f.px(f.theme.radius_card);
  float y = sheet.y + pad + header_h + row_gap;
  for (std::size_t i = 0; i < specs.size(); ++i) {
    const MoreRowSpec& spec = specs[i];
    const MeasuredRow& m = measured[i];
    const ColorRgba title_fg = spec.enabled ? f.theme.ink : f.theme.ink_secondary;
    WidgetBox row = button_box(std::string(spec.id), std::string(spec.title),
                               {item_x, y, inner_w, m.height}, title_fg, radius_card);
    row.bg_rgba = f.theme.raised;
    f.add(std::move(row));
    f.add(icon_box(std::string(spec.id) + "_icon", spec.icon,
                   {item_x + row_pad_x, y, icon_px, m.height}, title_fg, icon_px));
    const float text_y = y + (m.height - m.title_h - m.sub_h) * 0.5F;
    f.add(text_box(std::string(spec.id) + "_title", spec.title, {text_x, text_y, text_w, m.title_h},
                   title_fg, row_title_style, m.title_density));
    f.add(text_box(std::string(spec.id) + "_subtitle", spec.subtitle,
                   {text_x, text_y + m.title_h, text_w, m.sub_h}, f.theme.ink_secondary,
                   row_sub_style, m.sub_density));
    y += m.height + row_gap;
  }

  rows = {{"close"}, {"more_hide"}, {"more_settings"}, {"more_close"}};
  f.result.initial_focus_id = "more_hide";
  return sheet;
}

} // namespace

// The library, mood, and more sheets; the remaining sheets have no content yet (#91, #92).
Rect layout_sheet(Frame& f, FocusRows& rows) {
  const UiState& state = f.state;
  if (state.screen == UiScreen::Mood) {
    return layout_mood_sheet(f, rows);
  }
  if (state.screen == UiScreen::More) {
    return layout_more_sheet(f, rows);
  }
  const bool tv = f.form == FormFactor::Tv;
  const std::vector<VisualItem> no_items;
  const std::vector<VisualItem>& items =
      state.screen == UiScreen::Library ? state.visuals : no_items;
  const Rect area = sheet_area(f);
  const bool tall = state.screen == UiScreen::Library || state.screen == UiScreen::Settings ||
                    state.screen == UiScreen::FirstRun;

  const TextStyle title_style = header_style(f);
  const TextStyle item_style = tv ? TextStyle::TvCardName : TextStyle::Label;
  const float pad = f.px(16.0F);
  const float header_h = std::max(f.px(48.0F), f.line(title_style));
  const float item_h = std::max(f.px(52.0F), f.line(item_style));
  const float item_gap = f.px(10.0F);
  const float stride = item_h + item_gap;

  const std::size_t total_items = items.size();
  const float content_h =
      total_items > 0 ? static_cast<float>(total_items) * stride - item_gap : 0.0F;
  const float max_list_h = std::max(0.0F, area.h - 2.0F * pad - header_h - item_gap);
  const float list_h = std::min(content_h, max_list_h);
  const bool overflows = content_h > max_list_h;
  const bool show_scrollbar = overflows && list_h > 0.0F;
  const float fitted = 2.0F * pad + header_h + (total_items > 0 ? item_gap + list_h : 0.0F);
  const float height = tall || overflows ? area.h : std::min(area.h, fitted);
  const Rect sheet{area.x, area.y + area.h - height, area.w, height};
  const float max_scroll = show_scrollbar ? std::max(0.0F, content_h - list_h) : 0.0F;
  const float raw_scroll =
      std::isfinite(state.drawer_scroll_offset) ? state.drawer_scroll_offset : 0.0F;
  const float scroll = std::clamp(raw_scroll, 0.0F, max_scroll);

  const float bar_w = f.px(4.0F);
  const float bar_gap = f.px(6.0F);
  const float item_x = sheet.x + pad;
  const float item_w =
      std::max(0.0F, sheet.w - 2.0F * pad - (show_scrollbar ? bar_w + bar_gap : 0.0F));
  const float list_y = list_h > 0.0F ? sheet.y + pad + header_h + item_gap : sheet.y + sheet.h;
  const Rect list{item_x, list_y, item_w, list_h};

  f.result.drawer_scroll = DrawerScrollInfo{
      .open = true,
      .drawer_rect = sheet,
      .list_rect = list,
      .content_height = content_h,
      .scroll_offset = scroll,
      .max_scroll = max_scroll,
      .item_stride = stride,
  };

  if (height > 0.0F) {
    add_sheet_chrome(f, sheet, pad, header_h, item_gap, title_style);
  }

  std::vector<std::string> ids;
  if (total_items > 0 && list_h > 0.0F && stride > 0.0F) {
    const auto first = static_cast<std::size_t>(std::max(0.0F, std::floor(scroll / stride)));
    for (std::size_t i = first; i < total_items; ++i) {
      const float item_y = list_y + static_cast<float>(i) * stride - scroll;
      if (item_y >= list_y + list_h) {
        break;
      }
      if (item_y + item_h <= list_y) {
        continue;
      }
      std::string id = "drawer_item_" + std::to_string(i);
      const bool current = items[i].id == state.visual_id;
      WidgetBox row = text_box(id, items[i].title, {item_x, item_y, item_w, item_h},
                               current ? f.theme.ink_on_accent : f.theme.ink, item_style, f.text);
      const float text_pad = f.px(12.0F);
      row.available_text_width_px = std::max(0.0F, item_w - 2.0F * text_pad);
      row.label = ellipsize(item_style, items[i].title, row.available_text_width_px, f.text);
      row.text_width_px = measure_text(item_style, row.label, f.text);
      row.bg_rgba = current ? f.theme.accent : f.theme.raised;
      row.corner_radius = f.px(f.theme.radius_card);
      row.passive = false;
      row.focusable = true;
      row.touch_target = true;
      row.active = current;
      row.clip_rect = list;
      f.add(std::move(row));
      ids.push_back(std::move(id));
    }
  }

  if (show_scrollbar) {
    const float x = sheet.x + sheet.w - pad - bar_w;
    f.add(fill_box("drawer_scrollbar_track", {x, list_y, bar_w, list_h}, f.theme.raised,
                   bar_w * 0.5F));
    const float ratio = std::clamp(list_h / content_h, 0.0F, 1.0F);
    const float thumb_h = std::clamp(list_h * ratio, std::min(list_h, f.px(24.0F)), list_h);
    const float travel = max_scroll > 0.0F ? std::clamp(scroll / max_scroll, 0.0F, 1.0F) : 0.0F;
    f.add(fill_box("drawer_scrollbar_thumb",
                   {x, list_y + (list_h - thumb_h) * travel, bar_w, thumb_h}, f.theme.ink,
                   bar_w * 0.5F));
  }

  std::vector<FocusLink>& links = f.result.focus_links;
  for (std::size_t i = 0; i < ids.size(); ++i) {
    links.push_back(FocusLink{.from = ids[i],
                              .up = i > 0 ? ids[i - 1U] : "close",
                              .down = i + 1U < ids.size() ? ids[i + 1U] : "",
                              .left = "close"});
  }
  const std::string first_row = ids.empty() ? "" : ids.front();
  links.push_back(FocusLink{.from = "close", .down = first_row});
  f.result.initial_focus_id = first_row.empty() ? "close" : first_row;
  return sheet;
}

} // namespace spectrae::ui::detail
