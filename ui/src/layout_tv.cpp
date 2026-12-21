#include "layout_parts.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The TV only screens: the library of rows, and the hint with the remote's keys.
namespace spectrae::ui::detail {
namespace {

constexpr float kPreviewHeightDp = 300.0F;
constexpr float kCardWidthDp = 226.0F;
constexpr float kCardHeightDp = 127.0F;
constexpr float kCardGapDp = 20.0F;
constexpr float kRowTitleGapDp = 14.0F;
constexpr float kNameGapDp = 6.0F;
constexpr float kRowGapDp = 22.0F;
constexpr float kRowsTopGapDp = 16.0F;
constexpr float kFocusScale = 1.06F;
constexpr float kFocusRingDp = 5.0F;

using Row = TvRowItems;

struct Focus {
  std::size_t row = 0; // Position in the list of rows.
  std::size_t column = 0;
};

// The card the focus is on: the one named by the state, else the playing visual, else the first.
Focus focused_card(const UiState& state, const std::vector<Row>& rows) {
  std::optional<TvCardRef> ref = tv_card_ref(state.focused_id);
  if (!ref || !tv_card_visual(rows, *ref)) {
    ref = tv_first_card(state.visuals, rows, state.visual_id);
  }
  if (ref) {
    for (std::size_t i = 0; i < rows.size(); ++i) {
      if (rows[i].row == ref->row) {
        return {i, ref->column};
      }
    }
  }
  return {};
}

std::string card_label(const VisualItem& item, bool current, bool show_flashes) {
  std::string label = item.title;
  if (!item.author.empty()) {
    label += ", " + item.author;
  }
  if (current) {
    label += ", playing";
  }
  if (item.liked) {
    label += ", liked";
  }
  if (show_flashes) {
    label += ", flashes";
  }
  return label;
}

} // namespace

Rect layout_tv_library(Frame& f) {
  const UiState& state = f.state;
  const Viewport& viewport = f.result.viewport;
  const float width = static_cast<float>(viewport.width);
  const float height = static_cast<float>(viewport.height);
  const Rect screen{0.0F, 0.0F, width, height};
  f.result.library_scroll = {};

  const std::vector<Row> rows = tv_rows(state.visuals, state.library_filter);
  const Focus focus = focused_card(state, rows);

  const float preview_h = f.px(kPreviewHeightDp);
  const Rect rows_area{0.0F, preview_h, width, std::max(0.0F, height - preview_h)};
  const float outset = std::ceil(f.px(kTvFocusOutsetDp));
  const float content_x = f.safe.x + outset;
  const float safe_right = f.safe.x + f.safe.w;
  const float card_w = f.px(kCardWidthDp);
  const float thumb_h = f.px(kCardHeightDp);
  const float step = card_w + f.px(kCardGapDp);
  const float title_h = f.line(TextStyle::TvRowTitle);
  const float name_h = f.line(TextStyle::TvCardName);
  const float card_h = thumb_h + f.px(kNameGapDp) + name_h;
  const float row_h = title_h + f.px(kRowTitleGapDp) + card_h;
  const float stride = row_h + f.px(kRowGapDp);
  const float rows_top = preview_h + f.px(kRowsTopGapDp);
  const float top_shift = rows.empty() ? 0.0F : static_cast<float>(focus.row) * stride;

  WidgetBox panel = fill_box("library_panel", screen, f.theme.solid, 0.0F);
  panel.overscan_exempt = true;
  f.add(std::move(panel));

  // The focused visual as its thumbnail, scaled up. The preset itself is not loaded.
  const VisualItem* focused_item =
      rows.empty() ? nullptr : &state.visuals[rows[focus.row].items[focus.column]];
  WidgetBox preview =
      fill_box("tv_preview", {0.0F, 0.0F, width, preview_h},
               focused_item != nullptr && !focused_item->thumbnail.empty() ? ColorRgba{0, 0, 0, 0}
                                                                           : f.theme.raised,
               0.0F);
  if (focused_item != nullptr) {
    preview.image_key = focused_item->thumbnail;
    preview.image_placeholder_rgba = f.theme.raised;
  }
  preview.passive = true;
  preview.overscan_exempt = true;
  f.add(std::move(preview));

  if (focused_item != nullptr) {
    const float pad_x = f.px(26.0F);
    const float pad_y = f.px(14.0F);
    const float name_line = f.line(TextStyle::TvName);
    const float author_line = focused_item->author.empty() ? 0.0F : f.line(TextStyle::TvAuthor);
    const float max_w = f.safe.w * 0.72F - 2.0F * pad_x;
    const float text_w = std::min(
        max_w,
        std::ceil(std::max(measure_text(TextStyle::TvName, focused_item->title, f.text),
                           measure_text(TextStyle::TvAuthor, focused_item->author, f.text))));
    const float label_h = name_line + author_line + 2.0F * pad_y;
    const Rect label{f.safe.x, preview_h - f.px(24.0F) - label_h, text_w + 2.0F * pad_x, label_h};
    f.add(fill_box("tv_preview_label", label, f.theme.pane, f.px(f.theme.radius_panel)));
    f.add(text_box("tv_preview_name", focused_item->title,
                   {label.x + pad_x, label.y + pad_y, text_w, name_line}, f.theme.ink,
                   TextStyle::TvName, f.text));
    if (!focused_item->author.empty()) {
      f.add(text_box("tv_preview_author", focused_item->author,
                     {label.x + pad_x, label.y + pad_y + name_line, text_w, author_line},
                     f.theme.ink_secondary, TextStyle::TvAuthor, f.text));
    }
  }

  std::vector<FocusLink>& links = f.result.focus_links;
  if (rows.empty()) {
    const std::string_view message = state.library_filter == LibraryFilter::Liked
                                         ? "Press Up while a visual plays and it shows up here."
                                         : "No visuals available.";
    const float max_w = std::max(0.0F, f.safe.w - 2.0F * f.px(64.0F));
    const std::vector<std::string> lines = wrap_lines(TextStyle::TvButton, message, max_w, f.text);
    const float line_h = f.line(TextStyle::TvButton);
    float y = preview_h + (rows_area.h - static_cast<float>(lines.size()) * line_h) * 0.5F;
    for (std::size_t i = 0; i < lines.size(); ++i) {
      WidgetBox line = text_box(i == 0U ? "library_empty" : "library_empty_" + std::to_string(i),
                                lines[i], {f.safe.x + f.px(64.0F), y, max_w, line_h},
                                f.theme.ink_secondary, TextStyle::TvButton, f.text, true);
      f.add(std::move(line));
      y += line_h;
    }
    f.result.initial_focus_id.clear();
    f.result.library_scroll =
        LibraryScrollInfo{.open = true, .panel_rect = screen, .grid_rect = rows_area};
    return screen;
  }

  struct Laid {
    std::vector<std::string> ids; // Per column; empty for a card that is not laid out.
  };
  std::vector<Laid> laid(rows.size());
  std::array<float, kTvRowCount> scroll_out{};
  std::array<bool, kTvRowCount> present{};
  std::size_t drawn = 0;

  for (std::size_t i = 0; i < rows.size(); ++i) {
    const Row& row = rows[i];
    const auto row_index = static_cast<std::size_t>(row.row);
    const std::size_t n = row.items.size();
    present[row_index] = true;
    const float row_y = rows_top + static_cast<float>(i) * stride - top_shift;
    const bool row_visible = row_y + row_h > rows_area.y && row_y < height;

    // Scrolled the way the state says, and as little further as the remembered card needs.
    const std::size_t column =
        i == focus.row ? focus.column : std::min(state.tv_row_columns[row_index], n - 1U);
    const float max_scroll = std::max(0.0F, static_cast<float>(n - 1U) * step + content_x + card_w +
                                                outset - safe_right);
    const float need_left = static_cast<float>(column) * step;
    const float need_right = need_left + content_x + card_w + outset - safe_right;
    const float base = std::isfinite(state.tv_row_scroll[row_index])
                           ? std::clamp(state.tv_row_scroll[row_index], 0.0F, max_scroll)
                           : 0.0F;
    const float scroll = std::clamp(std::clamp(base, need_right, need_left), 0.0F, max_scroll);
    scroll_out[row_index] = scroll;

    if (row_visible) {
      WidgetBox title = text_box("tv_row_" + std::to_string(row_index), tv_row_label(row.row),
                                 {content_x, row_y, f.safe.w - outset, title_h}, f.theme.ink,
                                 TextStyle::TvRowTitle, f.text);
      title.clip_rect = rows_area;
      f.add(std::move(title));
    }

    laid[i].ids.assign(n, std::string());
    const float card_y = row_y + title_h + f.px(kRowTitleGapDp);
    for (std::size_t c = 0; c < n; ++c) {
      const float left = content_x + static_cast<float>(c) * step - scroll;
      if (left + card_w + step < 0.0F || left - step > width) {
        continue; // More than a card away from the screen.
      }
      const VisualItem& item = state.visuals[row.items[c]];
      const bool current = !state.visual_id.empty() && item.id == state.visual_id;
      const bool show_flashes = state.skip_flashing && item.flashing;
      const bool focused = i == focus.row && c == focus.column;
      const bool on_screen =
          left + card_w > 0.0F && left < width && card_y + card_h > rows_area.y && card_y < height;
      std::string id = tv_card_id(row.row, c);

      const Rect thumb{left, card_y, card_w, thumb_h};
      const float radius = f.px(f.theme.radius_card);
      WidgetBox card = button_box(id, card_label(item, current, show_flashes),
                                  {left, card_y, card_w, card_h}, f.theme.ink, radius);
      card.active = current;
      card.clip_rect = rows_area;
      card.focus_scale = kFocusScale;
      card.focus_ring_dp = kFocusRingDp;
      card.focus_rect = thumb;
      card.overscan_exempt = !focused;
      f.add(std::move(card));
      laid[i].ids[c] = id;
      if (!on_screen) {
        continue;
      }
      ++drawn;

      const auto part = [&](WidgetBox box) {
        box.clip_rect = rows_area;
        box.focus_owner = id;
        box.overscan_exempt = !focused;
        f.add(std::move(box));
      };
      WidgetBox bg = fill_box(id + "_bg", thumb, f.theme.raised, radius);
      bg.passive = true;
      part(std::move(bg));
      if (item.thumbnail.empty()) {
        part(text_box(
            id + "_name_on_picture", item.title,
            {thumb.x + f.px(10.0F), thumb.y, std::max(0.0F, thumb.w - f.px(20.0F)), thumb.h},
            f.theme.ink, TextStyle::TvCardName, f.text, true));
      }
      if (!item.thumbnail.empty() || current) {
        WidgetBox picture = fill_box(id + "_picture", thumb, {0, 0, 0, 0}, radius);
        picture.image_key = item.thumbnail;
        if (current) {
          picture.border_rgba = f.theme.accent;
          picture.border_width = f.px(3.0F);
        }
        picture.passive = true;
        part(std::move(picture));
      }
      const float inset = f.px(8.0F);
      const float badge_h = std::max(f.px(26.0F), f.line(TextStyle::Caption) + f.px(6.0F));
      if (show_flashes) {
        constexpr std::string_view kFlashes = "Flashes";
        const float text_w = std::ceil(measure_text(TextStyle::Caption, kFlashes, f.text));
        const float pill_w = std::min(thumb.w - 2.0F * inset, text_w + 2.0F * f.px(10.0F));
        WidgetBox badge =
            text_box(id + "_flashes", kFlashes, {thumb.x + inset, thumb.y + inset, pill_w, badge_h},
                     f.theme.ink, TextStyle::Caption, f.text, true);
        badge.bg_rgba = f.theme.pane;
        badge.corner_radius = badge_h * 0.5F;
        part(std::move(badge));
      }
      if (item.liked) {
        const float side = f.px(32.0F);
        WidgetBox heart = icon_box(id + "_heart", IconId::HeartFilled,
                                   {thumb.x + thumb.w - inset - side, thumb.y + inset, side, side},
                                   f.theme.ink, f.px(18.0F));
        heart.bg_rgba = f.theme.pane;
        heart.corner_radius = side * 0.5F;
        part(std::move(heart));
      }
      part(text_box(id + "_title", item.title,
                    {left, thumb.y + thumb.h + f.px(kNameGapDp), card_w, name_h},
                    f.theme.ink_secondary, TextStyle::TvCardName, f.text));
    }
  }

  // Left and Right walk along a row. Up and Down go to the card each row remembers.
  const auto at = [&](std::size_t row, std::size_t column) -> const std::string& {
    static const std::string kNone;
    return column < laid[row].ids.size() ? laid[row].ids[column] : kNone;
  };
  for (std::size_t i = 0; i < rows.size(); ++i) {
    const std::size_t n = rows[i].items.size();
    const auto remembered = [&](std::size_t other) {
      const auto other_index = static_cast<std::size_t>(rows[other].row);
      return std::min(state.tv_row_columns[other_index], rows[other].items.size() - 1U);
    };
    for (std::size_t c = 0; c < n; ++c) {
      if (laid[i].ids[c].empty()) {
        continue;
      }
      FocusLink link{.from = laid[i].ids[c]};
      if (c > 0U) {
        link.left = at(i, c - 1U);
      }
      link.right = at(i, c + 1U);
      if (i > 0U) {
        link.up = at(i - 1U, remembered(i - 1U));
      }
      if (i + 1U < rows.size()) {
        link.down = at(i + 1U, remembered(i + 1U));
      }
      links.push_back(std::move(link));
    }
  }

  f.result.initial_focus_id = tv_card_id(rows[focus.row].row, focus.column);
  f.result.library_scroll = LibraryScrollInfo{
      .open = true,
      .panel_rect = screen,
      .grid_rect = rows_area,
      .content_height = static_cast<float>(rows.size()) * stride,
      .scroll_offset = top_shift,
      .row_height = card_h,
      .row_stride = stride,
      .filtered_count = state.visuals.size(),
      .laid_out_cards = drawn,
      .tv_row_scroll = scroll_out,
      .tv_row_present = present,
  };
  return screen;
}

void layout_start_hint(Frame& f) {
  const bool tv = f.form == FormFactor::Tv;
  const bool drawing = tv || f.width_dp >= 560.0F;
  const TextStyle title_style = TextStyle::Title;
  const TextStyle body_style = tv ? TextStyle::TvAuthor : TextStyle::Paragraph;
  const TextStyle key_style = TextStyle::TvButton;
  constexpr std::string_view kTitle = "Put some music on and sit back";
  constexpr std::string_view kBody =
      "Visuals change on their own. OK shows the controls, Back hides them.";

  const float margin = tv ? 0.0F : f.px(16.0F);
  const float pad = f.px(30.0F);
  const float key_gap = f.px(22.0F);
  const float chevron = f.px(18.0F);
  const float circle = f.px(100.0F);
  const float key_h = f.line(key_style);
  const float stack_gap = f.px(10.0F);
  const float previous_w = std::ceil(measure_text(key_style, "Previous", f.text));
  const float next_w = std::ceil(measure_text(key_style, "Next", f.text));
  const float chevron_gap = f.px(6.0F);
  const float side_w = chevron + chevron_gap + std::max(previous_w, next_w);
  const float diagram_w = drawing ? 2.0F * side_w + 2.0F * key_gap + circle : 0.0F;
  const float diagram_h = drawing ? circle + 2.0F * (chevron + key_h + stack_gap) : 0.0F;
  const float text_gap = drawing ? f.px(28.0F) : 0.0F;
  const float text_w = tv ? f.px(320.0F)
                          : std::max(0.0F, std::min(f.safe.w - 2.0F * margin, f.px(758.0F)) -
                                               2.0F * pad - diagram_w - text_gap);
  const float card_w =
      std::min(f.safe.w - 2.0F * margin, 2.0F * pad + diagram_w + text_gap + text_w);

  const float inner_text_w = std::max(0.0F, card_w - 2.0F * pad - diagram_w - text_gap);
  const std::vector<std::string> title_lines =
      wrap_lines(title_style, kTitle, inner_text_w, f.text);
  const std::vector<std::string> body_lines = wrap_lines(body_style, kBody, inner_text_w, f.text);
  const float title_lh = f.line(title_style);
  const float body_lh = f.line(body_style);
  const float block_gap = f.px(12.0F);
  const float text_h = static_cast<float>(title_lines.size()) * title_lh + block_gap +
                       static_cast<float>(body_lines.size()) * body_lh;
  const float height = std::max(diagram_h, text_h) + 2.0F * pad;
  const float x = f.safe.x + margin;
  const float y = f.safe.y + f.safe.h - (tv ? 0.0F : f.px(20.0F)) - height;
  f.add(fill_box("start_hint", {x, y, card_w, height}, f.theme.pane,
                 f.px(tv ? f.theme.radius_tv : f.theme.radius_panel)));

  if (drawing) {
    const float cx = x + pad + diagram_w * 0.5F;
    const float cy = y + height * 0.5F;
    WidgetBox ok =
        fill_box("start_hint_ok", {cx - circle * 0.5F, cy - circle * 0.5F, circle, circle},
                 {0, 0, 0, 0}, circle * 0.5F);
    ok.border_rgba = f.theme.ink;
    ok.border_width = f.px(3.0F);
    ok.passive = true;
    f.add(std::move(ok));
    f.add(text_box("start_hint_ok_label", "OK",
                   {cx - circle * 0.5F, cy - circle * 0.5F, circle, circle}, f.theme.ink, key_style,
                   f.text, true));

    const auto key = [&](std::string id, std::string_view text, IconId icon, Rect icon_rect,
                         Rect text_rect, bool centered) {
      f.add(icon_box(id + "_icon", icon, icon_rect, f.theme.ink, chevron));
      f.add(text_box(id, text, text_rect, f.theme.ink, key_style, f.text, centered));
    };
    const float label_w = circle + 2.0F * key_gap;
    key("start_hint_like", "Like", IconId::ChevronUp,
        {cx - chevron * 0.5F, cy - circle * 0.5F - stack_gap - key_h - chevron, chevron, chevron},
        {cx - label_w * 0.5F, cy - circle * 0.5F - stack_gap - key_h, label_w, key_h}, true);
    key("start_hint_library", "Library", IconId::ChevronDown,
        {cx - chevron * 0.5F, cy + circle * 0.5F + stack_gap + key_h, chevron, chevron},
        {cx - label_w * 0.5F, cy + circle * 0.5F + stack_gap, label_w, key_h}, true);
    const float left_edge = cx - circle * 0.5F - key_gap;
    key("start_hint_previous", "Previous", IconId::ChevronLeft,
        {left_edge - previous_w - chevron_gap - chevron, cy - chevron * 0.5F, chevron, chevron},
        {left_edge - previous_w, cy - key_h * 0.5F, previous_w, key_h}, false);
    const float right_edge = cx + circle * 0.5F + key_gap;
    key("start_hint_next", "Next", IconId::ChevronRight,
        {right_edge + next_w + chevron_gap, cy - chevron * 0.5F, chevron, chevron},
        {right_edge, cy - key_h * 0.5F, next_w, key_h}, false);
  }

  const float text_x = x + pad + diagram_w + text_gap;
  float ty = y + (height - text_h) * 0.5F;
  add_wrapped(f, "start_hint_title", title_lines, text_x, ty, inner_text_w, title_lh, f.theme.ink,
              title_style, f.text);
  ty += block_gap;
  add_wrapped(f, "start_hint_body", body_lines, text_x, ty, inner_text_w, body_lh,
              f.theme.ink_secondary, body_style, f.text);
}

} // namespace spectrae::ui::detail
