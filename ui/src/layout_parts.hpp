#pragma once

#include "ui/layout.hpp"

#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

// What the layouts of the screens share. compute_layout() (layout.cpp) picks them.
namespace spectrae::ui::detail {

// Ids of the focusable widgets of each row, rows from top to bottom.
using FocusRows = std::vector<std::vector<std::string>>;

struct Frame {
  const UiState& state;
  const UiTheme& theme;
  LayoutResult& result;
  FormFactor form = FormFactor::Dock;
  float dp = 1.0F;       // Pixels per layout dp.
  float text = 1.0F;     // Pixels per dp of text.
  Rect safe{};           // Inside the insets, and on TV inside the safe area.
  float width_dp = 0.0F; // Of `safe`, before the 5% TV margins.

  [[nodiscard]] float px(float value) const {
    return value * dp;
  }
  [[nodiscard]] bool pointer() const {
    return result.input_mode == InputMode::Pointer;
  }
  // A text in the language of the UI.
  [[nodiscard]] std::string_view tr(const Phrase& phrase) const {
    return phrase.in(state.language);
  }
  [[nodiscard]] std::string tr(const Phrase& phrase,
                               std::initializer_list<std::string_view> args) const {
    return phrase.in(state.language, args);
  }
  [[nodiscard]] float line(TextStyle style) const {
    return line_height(style, text);
  }
  WidgetBox& add(WidgetBox box) {
    result.widgets.push_back(std::move(box));
    return result.widgets.back();
  }
};

// Too short for roomy layouts, such as a phone in landscape or half of a split screen.
inline constexpr float kShortHeightDp = 480.0F;
[[nodiscard]] inline bool is_short(const Frame& f) {
  return f.form != FormFactor::Tv && f.safe.h < f.px(kShortHeightDp);
}

// A fill behind other widgets.
[[nodiscard]] WidgetBox fill_box(std::string id, Rect rect, ColorRgba color, float radius);

// A focusable touch target, `label` said but not drawn. It turns white while it shows the focus.
[[nodiscard]] WidgetBox button_box(std::string id, std::string label, Rect rect, ColorRgba fg,
                                   float radius);

// Marks what is selected or on with the `accent` outline. The white fill belongs to the focus.
void mark_on(const Frame& f, WidgetBox& box);

// One line of text, cut with an ellipsis to the width of `rect`. Passive.
[[nodiscard]] WidgetBox text_box(std::string id, std::string_view text, Rect rect, ColorRgba fg,
                                 TextStyle style, float density, bool centered = false);

// An icon `size` pixels wide, centered in `rect`. Passive.
[[nodiscard]] WidgetBox icon_box(std::string id, IconId icon, Rect rect, ColorRgba fg, float size);

// The density, at most `preferred` and at least `floor`, at which `text` fits in `width` pixels.
[[nodiscard]] float fit_density(TextStyle style, std::string_view text, float width,
                                float preferred, float floor);

// The controls in the frame's form factor. Returns the top of the panel.
float layout_controls(Frame& frame, FocusRows& rows);

// The open sheet, with its focus links. Returns the sheet's bounds.
Rect layout_sheet(Frame& frame, FocusRows& rows);

// Greedily wraps `text` on spaces into lines that fit `max_width` pixels, and adds them as passive
// text boxes `<id_prefix>_<n>`, one per line from `y` down. `y` moves below the last line.
[[nodiscard]] std::vector<std::string> wrap_lines(TextStyle style, std::string_view text,
                                                  float max_width, float density);
void add_wrapped(Frame& f, std::string_view id_prefix, const std::vector<std::string>& lines,
                 float x, float& y, float width, float line_h, ColorRgba color, TextStyle style,
                 float density);

// The focus outline around a picture card on TV, which has no white fill to show it.
inline constexpr float kCardFocusRingDp = 5.0F;

// How far a focused row reaches past text that starts at its edge.
inline constexpr float kRowFocusPadDp = 8.0F;

// How far the TV focus outline, scaled card included, reaches past a widget, in dp. The library
// keeps this much clear of the safe area at the edges of a row.
inline constexpr float kTvFocusOutsetDp = 12.0F;

// What a screen reader says for a card of the library.
[[nodiscard]] std::string card_accessible_label(const Frame& f, const VisualItem& item,
                                                bool current, bool show_flashes);

// The TV library: the focused visual as a picture above rows of cards. Fills in the focus links
// itself and returns the bounds of the screen.
Rect layout_tv_library(Frame& frame);

// The one-time hint with a drawing of the remote's keys.
void layout_start_hint(Frame& frame);

// What floats over the screens.
enum class SoundSource : std::uint8_t {
  None,
  Microphone,
  DemoBeat,
  AudioFile,
  System,
};
// The capture that the host's `label` stands for.
[[nodiscard]] SoundSource sound_source(std::string_view label);
[[nodiscard]] std::string format_performance_line(const UiState& state);
void layout_performance(Frame& frame);
void layout_heart(Frame& frame, float message_bottom);
// One message centered in `area` above `bottom`, with its Undo button. `on_sheet` when it lies over
// the rows of a sheet and not over the visual.
[[nodiscard]] float message_height(const Frame& frame);
void layout_message(Frame& frame, Rect area, float bottom, bool on_sheet, FocusRows& rows);
// The tooltip of the hovered button.
void layout_tooltip(Frame& frame);

} // namespace spectrae::ui::detail
