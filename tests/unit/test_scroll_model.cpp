#include "shell/scroll_model.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <limits>
#include <string>
#include <utility>

using namespace spectrae;

namespace {

ui::WidgetBox row(std::string id, ui::Rect rect) {
  ui::WidgetBox widget;
  widget.id = std::move(id);
  widget.rect = rect;
  widget.clip_rect = ui::Rect{};
  return widget;
}

// A view from 100 to 300 on the screen, scrolled by 50 of 400.
ui::LayoutResult list_layout() {
  ui::LayoutResult layout;
  layout.focus_outset_px = 4.0F;
  layout.settings_scroll.content_rect = {0.0F, 100.0F, 300.0F, 200.0F};
  layout.settings_scroll.scroll_offset = 50.0F;
  layout.settings_scroll.max_scroll = 400.0F;
  return layout;
}

// Two columns of rows 100 apart, 90 high, in a view 250 high.
ui::LayoutResult library_layout() {
  ui::LayoutResult layout;
  layout.viewport.density_scale = 1.0F;
  layout.library_scroll.grid_rect = {0.0F, 100.0F, 300.0F, 250.0F};
  layout.library_scroll.chips_rect = {0.0F, 40.0F, 300.0F, 48.0F};
  layout.library_scroll.row_height = 90.0F;
  layout.library_scroll.row_stride = 100.0F;
  layout.library_scroll.columns = 2;
  layout.library_scroll.max_scroll = 750.0F;
  layout.library_scroll.chips_max_scroll = 200.0F;
  return layout;
}

} // namespace

TEST_CASE("scroll model clamps every list the same way", "[scroll_model]") {
  ui::UiState state;
  shell::ScrollModel scroll(state);
  ui::LayoutResult layout = list_layout();
  layout.library_scroll.scroll_offset = layout.library_scroll.chips_scroll_offset = 50.0F;
  layout.library_scroll.max_scroll = layout.library_scroll.chips_max_scroll = 400.0F;

  const auto check = [](float& offset, const auto& scroll_by) {
    offset = 50.0F;
    CHECK_FALSE(scroll_by(0.0F));
    CHECK_FALSE(scroll_by(std::numeric_limits<float>::quiet_NaN()));
    CHECK_FALSE(scroll_by(std::numeric_limits<float>::infinity()));
    CHECK(offset == 50.0F);
    CHECK(scroll_by(30.0F));
    CHECK(offset == 80.0F);
    CHECK(scroll_by(1000.0F));
    CHECK(offset == 400.0F);
    CHECK_FALSE(scroll_by(1000.0F));
    CHECK(scroll_by(-1000.0F));
    CHECK(offset == 0.0F);
  };
  check(state.library_scroll_offset,
        [&](float delta) { return scroll.scroll_library(layout.library_scroll, delta); });
  check(state.library_chip_scroll_offset,
        [&](float delta) { return scroll.scroll_library_chips(layout.library_scroll, delta); });

  const auto by_list = [&](float delta) {
    return scroll.scroll_list(layout.settings_scroll, delta);
  };
  for (const auto& [screen, offset] :
       {std::pair{ui::UiScreen::Settings, &state.settings_scroll_offset},
        std::pair{ui::UiScreen::SoundSource, &state.sound_source_scroll_offset},
        std::pair{ui::UiScreen::About, &state.about_scroll_offset},
        std::pair{ui::UiScreen::License, &state.license_scroll_offset}}) {
    state.screen = screen;
    CHECK(scroll.list_open());
    check(*offset, by_list);
  }
  state.screen = ui::UiScreen::Mood;
  CHECK_FALSE(scroll.list_open());
  CHECK_FALSE(by_list(30.0F));
}

TEST_CASE("scroll model reveals a focused row no further than it takes", "[scroll_model]") {
  ui::UiState state;
  state.screen = ui::UiScreen::Settings;
  state.focused_id = "row";
  state.settings_scroll_offset = 50.0F;
  shell::ScrollModel scroll(state);
  ui::LayoutResult layout = list_layout();

  const auto [y, h, expected] = GENERATE(table<float, float, float>({
      {150.0F, 40.0F, 50.0F},   // In view.
      {84.0F, 40.0F, 30.0F},    // Above, with room for the outline.
      {276.0F, 40.0F, 70.0F},   // Below.
      {-900.0F, 40.0F, 0.0F},   // Never past either end.
      {2000.0F, 40.0F, 400.0F}, //
      {124.0F, 300.0F, 70.0F},  // Longer than the view: its start shows.
  }));
  layout.widgets = {row("other", {0.0F, 900.0F, 300.0F, 40.0F}), row("row", {0.0F, y, 300.0F, h})};
  scroll.reveal_focus(layout);
  CHECK(state.settings_scroll_offset == expected);
}

TEST_CASE("scroll model leaves a list alone when the focus is outside it", "[scroll_model]") {
  ui::UiState state;
  shell::ScrollModel scroll(state);
  ui::LayoutResult layout = list_layout();
  layout.widgets = {row("close", {0.0F, 0.0F, 48.0F, 48.0F})};
  layout.widgets.front().clip_rect.reset();
  state.focused_id = "close";

  state.screen = ui::UiScreen::Settings;
  state.settings_scroll_offset = 50.0F;
  scroll.reveal_focus(layout);
  CHECK(state.settings_scroll_offset == 50.0F);

  // Close stands for the name and version at the top of About.
  state.screen = ui::UiScreen::About;
  state.about_scroll_offset = 50.0F;
  scroll.reveal_focus(layout);
  CHECK(state.about_scroll_offset == 0.0F);

  // A list that fits has nowhere to scroll to.
  state.screen = ui::UiScreen::Settings;
  layout.settings_scroll.max_scroll = 0.0F;
  scroll.reveal_focus(layout);
  CHECK(state.settings_scroll_offset == 0.0F);
}

TEST_CASE("scroll model reveals library cards and chips", "[scroll_model]") {
  ui::UiState state;
  state.screen = ui::UiScreen::Library;
  shell::ScrollModel scroll(state);
  ui::LayoutResult layout = library_layout();

  state.focused_id = ui::library_card_id(7); // Row 3 is not laid out: 300 to 390.
  scroll.reveal_focus(layout);
  CHECK(state.library_scroll_offset == 140.0F);
  layout.library_scroll.scroll_offset = 500.0F;
  scroll.reveal_focus(layout);
  CHECK(state.library_scroll_offset == 300.0F);

  state.focused_id = ui::library_chip_id(ui::LibraryFilter::Wild);
  layout.widgets = {row(state.focused_id, {280.0F, 40.0F, 80.0F, 48.0F})};
  scroll.reveal_focus(layout);
  CHECK(state.library_chip_scroll_offset == 96.0F); // 60 to its end, 36 of the next chip.
  CHECK(state.library_scroll_offset == 300.0F);

  state.library_filter = ui::LibraryFilter::Wild;
  layout.library_scroll.chips_max_scroll = 0.0F;
  scroll.show_filter(layout);
  CHECK(state.library_chip_scroll_offset == 0.0F);
  CHECK(state.library_scroll_offset == 0.0F);
}

TEST_CASE("scroll model opens the library on the current visual", "[scroll_model]") {
  ui::UiState state;
  state.screen = ui::UiScreen::Library;
  for (int i = 0; i < 20; ++i) {
    state.visuals.push_back({.id = std::to_string(i)});
  }
  shell::ScrollModel scroll(state);
  const ui::LayoutResult layout = library_layout();

  const auto [visual, expected] = GENERATE(table<std::string, float>({
      {"0", 0.0F},
      {"10", 400.0F}, // Row 5, with one row above it.
      {"19", 750.0F}, // The end of the list.
      {"gone", 0.0F},
  }));
  state.visual_id = visual;
  state.library_scroll_offset = 123.0F;
  scroll.show_current_visual(layout);
  CHECK(state.library_scroll_offset == expected);
}

TEST_CASE("scroll model keeps the place of a list that a sheet returns to", "[scroll_model]") {
  ui::UiState state;
  shell::ScrollModel scroll(state);
  const auto scroll_all = [&state] {
    state.library_scroll_offset = state.library_chip_scroll_offset = 10.0F;
    state.settings_scroll_offset = state.about_scroll_offset = 10.0F;
    state.sound_source_scroll_offset = state.license_scroll_offset = 10.0F;
    state.tv_row_scroll.fill(10.0F);
  };
  const bool returning = GENERATE(false, true);
  const float kept = returning ? 10.0F : 0.0F;

  scroll_all();
  scroll.enter(ui::UiScreen::Settings, returning);
  CHECK(state.settings_scroll_offset == kept);
  CHECK(state.about_scroll_offset == 10.0F);
  CHECK(state.library_scroll_offset == 0.0F);
  CHECK(state.library_chip_scroll_offset == 0.0F);
  CHECK(state.sound_source_scroll_offset == 0.0F);
  CHECK(state.license_scroll_offset == 0.0F);
  CHECK(state.tv_row_scroll.front() == 0.0F);

  scroll_all();
  scroll.enter(ui::UiScreen::About, returning);
  CHECK(state.about_scroll_offset == kept);
  CHECK(state.settings_scroll_offset == 10.0F);
}

TEST_CASE("scroll model keeps the same visuals when the columns change", "[scroll_model]") {
  ui::UiState state;
  state.screen = ui::UiScreen::Library;
  shell::ScrollModel scroll(state);
  ui::LibraryScrollInfo before = library_layout().library_scroll;
  before.scroll_offset = 600.0F; // Visual 12 is at the top.
  ui::LibraryScrollInfo after = before;
  after.columns = 3;
  after.row_stride = 80.0F;

  scroll.keep_visuals(before, after);
  CHECK(state.library_scroll_offset == 320.0F);
  after.max_scroll = 200.0F;
  scroll.keep_visuals(before, after);
  CHECK(state.library_scroll_offset == 200.0F);
}
