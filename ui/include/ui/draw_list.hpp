#pragma once

#include "ui/text.hpp"
#include "ui/theme.hpp"

#include <cstdint>
#include <numbers>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace spectrae::ui {

struct Rect {
  float x = 0.0F;
  float y = 0.0F;
  float w = 0.0F;
  float h = 0.0F;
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
  Lock,
  LockOpen,
  Mood,
  More,
  Mute,
  Settings,
  Logo,
};

// Names a value that changes while the layout stays the same. The draw list carries the tag and the
// renderer looks up the value when it draws, so an animation never forces a new layout (ADR-0006).
enum class AnimationTag {
  ChangeProgress, // Time played of the current visual: the ring around Stay.
};

// Current values of the animation tags, from 0 to 1.
struct AnimationValues {
  float change_progress = 0.0F;
};

// The value behind `tag`, clamped to [0, 1]; NaN counts as 0.
[[nodiscard]] float animation_value(AnimationTag tag, const AnimationValues& values) noexcept;

// Coordinates and sizes of all commands are viewport pixels. `clip_rect` cuts a command off,
// rounded out to whole target pixels.

struct DrawRectCmd {
  Rect rect{};
  std::optional<Rect> clip_rect;
  ColorRgba fill_rgba{};
  ColorRgba border_rgba{};
  float border_width = 0.0F; // Inside the edge of `rect`.
  float corner_radius = 0.0F;
  bool is_focus_ring = false;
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
};

// An icon as large as fits in `rect`, centered, and moved to whole target pixels.
struct DrawIconCmd {
  IconId icon = IconId::Close;
  Rect rect{};
  std::optional<Rect> clip_rect;
  ColorRgba tint_rgba{255, 255, 255, 255}; // The logo keeps its colors and takes only the alpha.
};

// An image from the renderer's IImageProvider, cropped around its center to fill `rect`.
struct DrawImageCmd {
  std::string key;
  Rect rect{};
  std::optional<Rect> clip_rect;
  float corner_radius = 0.0F;
  ColorRgba placeholder_rgba = UiTheme{}.raised; // Fills `rect` while the image is missing.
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
};

using DrawCmd = std::variant<DrawRectCmd, DrawTextCmd, DrawIconCmd, DrawImageCmd, DrawArcCmd>;

// Drawn in order: later commands cover earlier ones.
struct DrawList {
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::vector<DrawCmd> commands;
};

} // namespace spectrae::ui
