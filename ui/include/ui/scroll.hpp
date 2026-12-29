#pragma once

namespace spectrae::ui {

// Along the axis a list scrolls, in viewport pixels.
struct ScrollSpan {
  float start = 0.0F;
  float end = 0.0F;
};

// The offset kept within [0, max_scroll]; 0 when it is not finite.
[[nodiscard]] float clamp_scroll(float offset, float max_scroll) noexcept;

// The offset that brings `item` into `view`, both as seen at `offset`, moving no further than
// needed. An item that is longer than the view shows its start.
[[nodiscard]] float reveal_scroll(float offset, float max_scroll, ScrollSpan item,
                                  ScrollSpan view) noexcept;

} // namespace spectrae::ui
