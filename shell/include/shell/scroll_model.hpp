#pragma once

#include "ui/layout.hpp"

#include <cstddef>

namespace spectrae::shell {

// Used on the host's render/input thread. Writes only the scroll offsets of the UiState it was
// built with, which must outlive it. The layouts passed in must be of that state as it is now,
// except that reveal_focus() also takes the one from before the focus moved.
class ScrollModel {
public:
  explicit ScrollModel(ui::UiState& state) : state_(state) {}
  ScrollModel(const ScrollModel&) = delete;
  ScrollModel& operator=(const ScrollModel&) = delete;

  // Move by viewport pixels, positive towards the end, and return true if the offset changed.
  bool scroll_library(const ui::LibraryScrollInfo& library, float delta_y);
  bool scroll_library_chips(const ui::LibraryScrollInfo& library, float delta_x);
  // The open list of rows or license text.
  bool scroll_list(const ui::SettingsScrollInfo& list, float delta_y);
  [[nodiscard]] bool list_open() const;

  // A new screen starts at the top, but Settings and About keep their place when a sheet opened
  // from them returns to them.
  void enter(ui::UiScreen next, bool returning);
  void reset_library();
  // Takes over the offsets of the open screen as the layout clamped them.
  void settle(const ui::LayoutResult& current);
  // TV: how far each row is scrolled follows the focus.
  void settle_tv_rows(const ui::LibraryScrollInfo& library);

  // Scrolls the open screen just far enough to show the focused widget.
  void reveal_focus(const ui::LayoutResult& current);
  // Scrolls the grid to the top and shows the chip of the selected filter.
  void show_filter(const ui::LayoutResult& current);
  // Scrolls the grid to the current visual and shows the chip of the selected filter.
  void show_current_visual(const ui::LayoutResult& current);

  // After a new viewport: keep the same visuals at the top, or put a license line there.
  void keep_visuals(const ui::LibraryScrollInfo& before, const ui::LibraryScrollInfo& after);
  void show_license_line(std::size_t line, float line_height);

private:
  [[nodiscard]] float* list_offset() const;
  void reveal_chip(const ui::LayoutResult& current, ui::LibraryFilter filter);

  ui::UiState& state_;
};

} // namespace spectrae::shell
