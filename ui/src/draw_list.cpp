#include "ui/draw_list.hpp"

#include "ui/ui_state.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <type_traits>
#include <utility>

namespace spectrae::ui {
namespace {

float held(float value) noexcept {
  return value > 0.0F ? std::min(value, 1.0F) : 0.0F; // False for NaN.
}

} // namespace

float animation_value(AnimationTag tag, const AnimationValues& values) noexcept {
  float value = 0.0F;
  switch (tag) {
  case AnimationTag::ChangeProgress:
    value = values.change_progress;
    break;
  }
  return held(value);
}

AnimationValues animation_values(const UiState& state) noexcept {
  return {.change_progress = state.ring_progress, .reveals = state.reveals};
}

Surface surface_of(const DrawCmd& command) noexcept {
  return std::visit([](const auto& cmd) { return cmd.surface; }, command);
}

Reveal reveal_of(Surface surface, const Reveals& reveals, const DrawList& list) noexcept {
  if (surface == kStill || surface >= kSurfaceCount) {
    return {};
  }
  const float value = held(reveals[surface]);
  const bool slides = surface < kUiScreenCount;
  if (slides && list.drawers[surface] > 0.0F) {
    return {.opacity = 1.0F, .offset = std::round((1.0F - value) * list.drawers[surface])};
  }
  return {.opacity = value,
          .offset = slides ? std::round((1.0F - value) * list.slide_distance) : 0.0F};
}

DrawCmd apply_reveal(DrawCmd command, const Reveal& reveal) {
  const float down = reveal.offset;
  const auto fade = [opacity = reveal.opacity](ColorRgba& color) {
    color.a = static_cast<std::uint8_t>(std::lround(static_cast<float>(color.a) * opacity));
  };
  std::visit(
      [&](auto& cmd) {
        using Cmd = std::decay_t<decltype(cmd)>;
        if (cmd.clip_rect.has_value()) {
          cmd.clip_rect->y += down;
        }
        if constexpr (std::is_same_v<Cmd, DrawTextCmd>) {
          cmd.y += down;
          fade(cmd.color_rgba);
        } else if constexpr (std::is_same_v<Cmd, DrawArcCmd>) {
          cmd.center_y += down;
          fade(cmd.color_rgba);
        } else {
          cmd.rect.y += down;
          if constexpr (std::is_same_v<Cmd, DrawRectCmd>) {
            fade(cmd.fill_rgba);
            fade(cmd.border_rgba);
          } else if constexpr (std::is_same_v<Cmd, DrawIconCmd>) {
            fade(cmd.tint_rgba);
          } else {
            fade(cmd.placeholder_rgba);
            cmd.opacity *= reveal.opacity;
          }
        }
      },
      command);
  return command;
}

} // namespace spectrae::ui
