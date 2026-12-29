#include "shell/scroll_model.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>

namespace spectrae::shell {
namespace {

using ui::UiScreen;

// How much of the strip past a chip comes into view with it.
constexpr float kChipPeekDp = 36.0F;

// One scrolling list, along the axis it scrolls.
struct ScrollList {
  float& offset; // In UiState.
  float drawn;   // The offset the layout used.
  float max_scroll;
};

struct Span {
  float start;
  float end;
};

ScrollList grid_of(ui::UiState& state, const ui::LibraryScrollInfo& library) {
  return {state.library_scroll_offset, library.scroll_offset, library.max_scroll};
}

ScrollList chips_of(ui::UiState& state, const ui::LibraryScrollInfo& library) {
  return {state.library_chip_scroll_offset, library.chips_scroll_offset, library.chips_max_scroll};
}

void scroll_to(const ScrollList& list, float offset) {
  list.offset = std::clamp(offset, 0.0F, std::max(list.max_scroll, 0.0F));
}

bool scroll_by(const ScrollList& list, float delta) {
  if (!std::isfinite(delta) || delta == 0.0F) {
    return false;
  }
  const float before = list.offset;
  scroll_to(list, list.drawn + delta);
  return std::abs(list.offset - before) > 1e-4F;
}

// Scrolls no further than it takes to bring `item` into `view`, both as drawn. An item that is
// longer than the view shows its start.
void reveal(const ScrollList& list, Span item, Span view) {
  float next = list.drawn;
  if (item.start < view.start || item.end - item.start > view.end - view.start) {
    next += item.start - view.start;
  } else if (item.end > view.end) {
    next += item.end - view.end;
  }
  scroll_to(list, next);
}

} // namespace

bool ScrollModel::scroll_library(const ui::LibraryScrollInfo& library, float delta_y) {
  return scroll_by(grid_of(state_, library), delta_y);
}

bool ScrollModel::scroll_library_chips(const ui::LibraryScrollInfo& library, float delta_x) {
  return scroll_by(chips_of(state_, library), delta_x);
}

bool ScrollModel::scroll_list(const ui::SettingsScrollInfo& list, float delta_y) {
  float* const offset = list_offset();
  return offset != nullptr && scroll_by({*offset, list.scroll_offset, list.max_scroll}, delta_y);
}

bool ScrollModel::list_open() const {
  return list_offset() != nullptr;
}

float* ScrollModel::list_offset() const {
  switch (state_.screen) {
  case UiScreen::Settings:
    return &state_.settings_scroll_offset;
  case UiScreen::SoundSource:
    return &state_.sound_source_scroll_offset;
  case UiScreen::About:
    return &state_.about_scroll_offset;
  case UiScreen::License:
    return &state_.license_scroll_offset;
  default:
    return nullptr;
  }
}

void ScrollModel::enter(UiScreen next, bool returning) {
  reset_library();
  state_.sound_source_scroll_offset = 0.0F;
  state_.license_scroll_offset = 0.0F;
  state_.tv_row_scroll = {};
  if (next == UiScreen::Settings && !returning) {
    state_.settings_scroll_offset = 0.0F;
  } else if (next == UiScreen::About && !returning) {
    state_.about_scroll_offset = 0.0F;
  }
}

void ScrollModel::reset_library() {
  state_.library_scroll_offset = 0.0F;
  state_.library_chip_scroll_offset = 0.0F;
}

void ScrollModel::settle(const ui::LayoutResult& current) {
  if (state_.screen == UiScreen::Library) {
    state_.library_scroll_offset = current.library_scroll.scroll_offset;
    state_.library_chip_scroll_offset = current.library_scroll.chips_scroll_offset;
  } else if (float* const offset = list_offset()) {
    *offset = current.settings_scroll.scroll_offset;
  }
}

void ScrollModel::settle_tv_rows(const ui::LibraryScrollInfo& library) {
  for (std::size_t row = 0; row < ui::kTvRowCount; ++row) {
    if (library.tv_row_present[row]) {
      state_.tv_row_scroll[row] = library.tv_row_scroll[row];
    }
  }
}

void ScrollModel::reveal_focus(const ui::LayoutResult& current) {
  if (state_.screen == UiScreen::Library) {
    const ui::LibraryScrollInfo& library = current.library_scroll;
    if (const std::optional<std::size_t> card = ui::library_card_index(state_.focused_id)) {
      // From the index: the grid lays out only the cards near the view.
      const float top = static_cast<float>(*card / library.columns) * library.row_stride;
      reveal(grid_of(state_, library), {top, top + library.row_height},
             {library.scroll_offset, library.scroll_offset + library.grid_rect.h});
    } else if (const std::optional<ui::LibraryFilter> chip =
                   ui::library_filter_for_chip(state_.focused_id)) {
      reveal_chip(current, *chip);
    }
    return;
  }
  float* const offset = list_offset();
  if (offset == nullptr) {
    return;
  }
  const ui::SettingsScrollInfo& info = current.settings_scroll;
  const ScrollList list{*offset, info.scroll_offset, info.max_scroll};
  // Above the first row of About are the name and version, which no focus reaches.
  if (info.max_scroll <= 0.0F ||
      (state_.screen == UiScreen::About && state_.focused_id == "close")) {
    scroll_to(list, 0.0F);
    return;
  }
  const auto focused = std::find_if(
      current.widgets.begin(), current.widgets.end(), [this](const ui::WidgetBox& widget) {
        return widget.id == state_.focused_id && widget.clip_rect.has_value();
      });
  if (focused != current.widgets.end()) {
    // With room for the focus outline.
    const ui::Rect& view = info.content_rect;
    reveal(list, {focused->rect.y, focused->rect.y + focused->rect.h},
           {view.y + current.focus_outset_px, view.y + view.h - current.focus_outset_px});
  }
}

void ScrollModel::reveal_chip(const ui::LayoutResult& current, ui::LibraryFilter filter) {
  const ui::LibraryScrollInfo& library = current.library_scroll;
  const ScrollList chips = chips_of(state_, library);
  if (library.chips_max_scroll <= 0.0F) {
    scroll_to(chips, 0.0F);
    return;
  }
  const auto chip = std::find_if(
      current.widgets.begin(), current.widgets.end(),
      [id = ui::library_chip_id(filter)](const ui::WidgetBox& widget) { return widget.id == id; });
  if (chip != current.widgets.end()) {
    // The next chip shows beside it, to show that the strip goes on.
    const ui::Rect& view = library.chips_rect;
    const float peek = std::clamp((view.w - chip->rect.w) * 0.5F, 0.0F,
                                  kChipPeekDp * current.viewport.density_scale);
    reveal(chips, {chip->rect.x, chip->rect.x + chip->rect.w},
           {view.x + peek, view.x + view.w - peek});
  }
}

void ScrollModel::show_filter(const ui::LayoutResult& current) {
  state_.library_scroll_offset = 0.0F;
  reveal_chip(current, state_.library_filter);
}

void ScrollModel::show_current_visual(const ui::LayoutResult& current) {
  show_filter(current);
  const ui::LibraryScrollInfo& library = current.library_scroll;
  const std::optional<std::size_t> position =
      ui::find_filtered_position(state_.visuals, state_.library_filter, state_.visual_id);
  if (!position || library.row_stride <= 0.0F) {
    return;
  }
  // As close to the middle as a whole row at the top allows. The playing row still fits below the
  // rows above it, because they take at most the room that is left beside it.
  const std::size_t row = *position / library.columns;
  const float spare_rows =
      std::max(0.0F, library.grid_rect.h - library.row_height) / library.row_stride;
  const std::size_t above = std::min(row, static_cast<std::size_t>(std::lround(spare_rows * 0.5F)));
  scroll_to(grid_of(state_, library), static_cast<float>(row - above) * library.row_stride);
}

void ScrollModel::keep_visuals(const ui::LibraryScrollInfo& before,
                               const ui::LibraryScrollInfo& after) {
  if (before.row_stride <= 0.0F) {
    return;
  }
  const float visuals =
      before.scroll_offset / before.row_stride * static_cast<float>(before.columns);
  scroll_to(grid_of(state_, after), visuals / static_cast<float>(after.columns) * after.row_stride);
}

void ScrollModel::show_license_line(std::size_t line, float line_height) {
  state_.license_scroll_offset = static_cast<float>(line) * line_height; // The layout clamps it.
}

} // namespace spectrae::shell
