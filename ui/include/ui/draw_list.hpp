#pragma once

#include "ui/text.hpp"
#include "ui/theme.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace spectrae::ui {

struct UiState;

struct Rect {
  float x = 0.0F;
  float y = 0.0F;
  float w = 0.0F;
  float h = 0.0F;

  bool operator==(const Rect&) const = default;
};

// The files in assets/icons/ui/, then the app logo.
enum class IconId {
  ChevronDown,
  ChevronLeft,
  ChevronRight,
  ChevronUp,
  Close,
  Export,
  Fullscreen,
  Grid,
  Heart,
  HeartFilled,
  Hide,
  Import,
  Mood,
  More,
  Mute,
  Pause,
  Pin,
  PinFilled,
  Play,
  PlayPause,
  Settings,
  SkipNext,
  SkipPrevious,
  Logo,
};

// Names a value that changes while the layout stays the same. The draw list carries the tag and the
// renderer looks up the value when it draws, so an animation never forces a new layout (ADR-0006).
enum class AnimationTag {
  ChangeProgress, // Time played of the current visual: the ring around Stay.
};

// What a command belongs to: a screen's panel, the message shown with a screen, or kStill for what
// never moves. panel_surface() and message_surface() in ui_state.hpp give the numbers. Each surface
// comes and goes on its own, so several can be on their way at once.
using Surface = std::uint8_t;
inline constexpr Surface kStill = 0;
inline constexpr std::size_t kUiScreenCount = 10;
inline constexpr std::size_t kSurfaceCount = 2U * kUiScreenCount;

// How far each surface has come in, from 0 (gone) to 1 (at rest). By Surface.
using Reveals = std::array<float, kSurfaceCount>;
[[nodiscard]] constexpr Reveals all_revealed(float value = 1.0F) {
  Reveals reveals{};
  reveals.fill(value);
  return reveals;
}

// Current values of the animations, from 0 to 1.
struct AnimationValues {
  float change_progress = 0.0F;
  Reveals reveals = all_revealed();
};

// The current values for `state`, which every renderer reads when it draws.
[[nodiscard]] AnimationValues animation_values(const UiState& state) noexcept;

// The value behind `tag`, clamped to [0, 1]; NaN counts as 0.
[[nodiscard]] float animation_value(AnimationTag tag, const AnimationValues& values) noexcept;

// Coordinates and sizes of all commands are viewport pixels. `clip_rect` cuts a command off,
// rounded out to whole target pixels. A command with a `surface` moves with it, see Reveal.

struct DrawRectCmd {
  Rect rect{};
  std::optional<Rect> clip_rect;
  ColorRgba fill_rgba{};
  ColorRgba border_rgba{};
  float border_width = 0.0F; // Inside the edge of `rect`.
  float corner_radius = 0.0F;
  bool is_focus_ring = false;
  Surface surface = kStill;

  bool operator==(const DrawRectCmd&) const = default;
};

// One line of text. `x`, `y` is the top left corner of the line box; a positive `max_width` cuts
// the text off there.
struct DrawTextCmd {
  std::string text;
  float x = 0.0F;
  float y = 0.0F;
  float max_width = 0.0F;
  std::optional<Rect> clip_rect;
  ColorRgba color_rgba{};
  TextStyle style = TextStyle::Label;
  float density = 1.0F;
  Surface surface = kStill;

  bool operator==(const DrawTextCmd&) const = default;
};

// An icon as large as fits in `rect`, centered, and moved to whole target pixels.
struct DrawIconCmd {
  IconId icon = IconId::Close;
  Rect rect{};
  std::optional<Rect> clip_rect;
  ColorRgba tint_rgba{255, 255, 255, 255}; // The logo keeps its colors and takes only the alpha.
  Surface surface = kStill;

  bool operator==(const DrawIconCmd&) const = default;
};

// An image from the renderer's IImageProvider, cropped around its center to fill `rect`.
struct DrawImageCmd {
  std::string key;
  Rect rect{};
  std::optional<Rect> clip_rect;
  float corner_radius = 0.0F;
  ColorRgba placeholder_rgba = UiTheme{}.raised; // Fills `rect` while the image is missing.
  float opacity = 1.0F;                          // Of the image; the placeholder has its own alpha.
  Surface surface = kStill;

  bool operator==(const DrawImageCmd&) const = default;
};

// An arc with round caps that grows clockwise from `start_angle` to a full circle as the value of
// `sweep` goes from 0 (nothing drawn) to 1.
struct DrawArcCmd {
  float center_x = 0.0F;
  float center_y = 0.0F;
  float radius = 0.0F; // To the middle of the stroke.
  float stroke_width = 0.0F;
  float start_angle = -std::numbers::pi_v<float> / 2.0F; // Radians clockwise from the right.
  AnimationTag sweep = AnimationTag::ChangeProgress;
  std::optional<Rect> clip_rect;
  ColorRgba color_rgba{};
  Surface surface = kStill;

  bool operator==(const DrawArcCmd&) const = default;
};

using DrawCmd = std::variant<DrawRectCmd, DrawTextCmd, DrawIconCmd, DrawImageCmd, DrawArcCmd>;

// Drawn in order: later commands cover earlier ones.
struct DrawList {
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::vector<DrawCmd> commands;
  float slide_distance = 0.0F; // How far below their place panels start.
  // By UiScreen: how far below their place drawers start, which come all the way up from below the
  // screen without a fade. 0 for every other panel, and for a drawer another one takes the place
  // of, which leaves like a panel.
  std::array<float, kUiScreenCount> drawers{};

  bool operator==(const DrawList&) const = default;
};

[[nodiscard]] Surface surface_of(const DrawCmd& command) noexcept;

// How a surface is drawn while it comes or goes.
struct Reveal {
  float opacity = 1.0F;
  // How much lower: whole pixels, so text stays sharp while it moves. Messages only fade, and the
  // drawers only move.
  float offset = 0.0F;
};
[[nodiscard]] Reveal reveal_of(Surface surface, const Reveals& reveals,
                               const DrawList& list) noexcept;

[[nodiscard]] DrawCmd apply_reveal(DrawCmd command, const Reveal& reveal);

} // namespace spectrae::ui
