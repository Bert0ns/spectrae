#include "ui/draw_list.hpp"

#include "ui/ui_state.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <type_traits>
#include <utility>

namespace spectrae::ui {

float animation_value(AnimationTag tag, const AnimationValues& values) noexcept {
  float value = 0.0F;
  switch (tag) {
  case AnimationTag::ChangeProgress:
    value = values.change_progress;
    break;
  case AnimationTag::Reveal:
    value = values.reveal;
    break;
  }
  return value > 0.0F ? std::min(value, 1.0F) : 0.0F; // False for NaN.
}

AnimationValues animation_values(const UiState& state) noexcept {
  return {.change_progress = state.ring_progress, .reveal = state.panel_reveal};
}

bool has_reveal(const DrawCmd& command) noexcept {
  return std::visit([](const auto& cmd) { return cmd.reveal; }, command);
}

float reveal_offset(float reveal, float slide_distance) noexcept {
  return std::round((1.0F - reveal) * slide_distance);
}

DrawCmd apply_reveal(DrawCmd command, float reveal, float slide_distance) {
  const float down = reveal_offset(reveal, slide_distance);
  const auto fade = [reveal](ColorRgba& color) {
    color.a = static_cast<std::uint8_t>(std::lround(static_cast<float>(color.a) * reveal));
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
            cmd.opacity *= reveal;
          }
        }
      },
      command);
  return command;
}

} // namespace spectrae::ui
