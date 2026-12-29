#pragma once

#include "ui/draw_list.hpp"
#include "ui/text.hpp"
#include "ui/theme.hpp"
#include "ui/ui_state.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace spectrae::ui {

// How the controls are arranged; see "Form factors" in docs/ui/spec.md.
enum class FormFactor : std::uint8_t {
  Tv,
  Bar,      // One row along the bottom.
  WideDock, // A stacked panel, 452 dp wide and centered.
  Dock,     // A stacked panel as wide as the screen.
};

// Picked from the size in dp left inside the insets.
[[nodiscard]] FormFactor form_factor(const Viewport& viewport, InputMode input_mode) noexcept;

// True where the sheet of `screen` is a drawer: it comes up from the bottom edge, leaves the top of
// the visual in view, and a finger can pull it down. Every sheet but the first run and No sound yet
// is one on a touch screen of any size, and in a desktop window as narrow as a phone.
[[nodiscard]] bool is_drawer(UiScreen screen, const Viewport& viewport,
                             InputMode input_mode) noexcept;

// One element: a button, a panel, one line of text, or an icon on top of one of those.
struct WidgetBox {
  std::string id;
  std::string label; // Text drawn in the box.
  Rect rect{};
  std::optional<Rect> clip_rect;
  ColorRgba fg_rgba{};
  ColorRgba bg_rgba{};
  bool focusable = false;
  bool touch_target = false;
  bool visible = true;
  bool active = false;
  bool center_text = true;
  float text_width_px = 0.0F;
  float available_text_width_px = 0.0F;
  TextStyle text_style = TextStyle::Label;
  float text_density = 1.0F; // Pixels per dp of the label: text_density() or less.
  float corner_radius = 8.0F;

  // What a button without its own text says, for tooltips' and screen readers' sake. On a passive
  // box, the text its lines make up: they name it as `focus_owner` and are read as one piece.
  std::string accessible_label{};
  std::optional<IconId> icon{}; // Centered, in `fg_rgba`.
  float icon_px = 0.0F;
  std::string image_key{}; // Drawn over `bg_rgba` when non-empty.
  ColorRgba image_placeholder_rgba{0, 0, 0, 0};
  ColorRgba border_rgba{0, 0, 0, 0}; // Inner border around `rect`, `border_width` wide.
  float border_width = 0.0F;
  ColorRgba outline_rgba{0, 0, 0, 0}; // Outline around the icon, `outline_px` wide.
  float outline_px = 0.0F;
  ColorRgba track_rgba{0, 0, 0, 0}; // Ring just inside the box, `ring_px` wide.
  ColorRgba arc_rgba{0, 0, 0, 0};   // The elapsed time, on that ring.
  float ring_px = 0.0F;
  bool passive = false;     // Only drawn: clicks and the pointer go to what is below.
  Surface surface = kStill; // What it comes and goes with.

  // What pressing this widget dispatches; empty for passive widgets and controls that do not map
  // to one action (such as the bass slider).
  std::optional<UiAction> action{};
  UiActionArgs action_args{};

  // Focus. A button with `focus_fill` turns white with dark text while it shows the focus, and so
  // do the widgets inside it that name it as `focus_owner`. `focus_pad_dp` widens a row whose text
  // starts at its edge, and `focus_bg_rgba` is what an owned fill turns into on the white one.
  // `focus_scale` grows the widget and its owned ones around its center. `focus_rect` is what the
  // outline goes around, and the white fill if there is one; `focus_ring_dp` is a wider outline
  // without a gap (the picture cards).
  bool focus_fill = false;
  float focus_pad_dp = 0.0F;
  std::optional<ColorRgba> focus_bg_rgba{};
  float focus_scale = 1.0F;
  float focus_ring_dp = 0.0F;
  std::optional<Rect> focus_rect{};
  std::string focus_owner{};
  // The picture and cards that scroll past the screen edge may reach into the TV overscan area.
  bool overscan_exempt = false;

  bool operator==(const WidgetBox&) const = default;
};

struct FocusLink {
  std::string from;
  std::string up{};
  std::string down{};
  std::string left{};
  std::string right{};

  bool operator==(const FocusLink&) const = default;
};

struct LibraryScrollInfo {
  bool open = false;
  Rect panel_rect{};
  Rect grid_rect{};
  Rect chips_rect{};
  float content_height = 0.0F;
  float scroll_offset = 0.0F;
  float max_scroll = 0.0F;
  float row_height = 0.0F;
  float row_stride = 0.0F;
  std::size_t columns = 1;
  float chips_content_width = 0.0F;
  float chips_scroll_offset = 0.0F;
  float chips_max_scroll = 0.0F;
  std::size_t filtered_count = 0;
  std::size_t laid_out_cards = 0;
  // TV: where each row (by TvRow) is scrolled to once the focus is in view, and which rows exist.
  std::array<float, kTvRowCount> tv_row_scroll{};
  std::array<bool, kTvRowCount> tv_row_present{};

  bool operator==(const LibraryScrollInfo&) const = default;
};

// The open list of rows: Settings, Listening to, or About. Or the lines of a license.
struct SettingsScrollInfo {
  bool open = false;
  std::string_view title{}; // The sheet's, a literal.
  Rect panel_rect{};
  Rect content_rect{};
  Rect bass_slider_rect{};
  float content_height = 0.0F;
  float scroll_offset = 0.0F;
  float max_scroll = 0.0F;
  float item_stride = 0.0F;
  float line_height = 0.0F; // Of a license, else 0.

  bool operator==(const SettingsScrollInfo&) const = default;
};

struct LayoutResult {
  Viewport viewport{};
  InputMode input_mode = InputMode::Pointer;
  Language language = Language::English;
  bool overlay_visible = true;
  bool visual_covered = false; // An opaque background fills the viewport.
  Surface panel = kStill;      // Of the open screen.
  bool focus_visible = false;  // Draw the ring around focused_id.
  // How far the outline of the focused widget reaches past its box, in pixels.
  float focus_outset_px = 0.0F;
  std::string initial_focus_id;
  std::string focused_id;
  // What a finger can pull down: the open drawer, down to the screen's edge, or the controls on a
  // touch screen. Empty otherwise.
  Rect drawer_rect{};
  LibraryScrollInfo library_scroll{};
  SettingsScrollInfo settings_scroll{};
  std::vector<WidgetBox> widgets;
  std::vector<FocusLink> focus_links;
  DrawList draw_list;

  bool operator==(const LayoutResult&) const = default;
};

[[nodiscard]] DrawList build_draw_list(const LayoutResult& layout,
                                       const UiTheme& theme = default_dark_theme());

[[nodiscard]] LayoutResult compute_layout(const UiState& state, const Viewport& viewport,
                                          InputMode input_mode,
                                          const UiTheme& theme = default_dark_theme());

[[nodiscard]] std::string apply_dpad_sequence(const LayoutResult& layout, std::string initial_focus,
                                              std::span<const DPadKey> keys);

} // namespace spectrae::ui
