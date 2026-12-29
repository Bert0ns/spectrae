#include "ui/scroll.hpp"

#include <algorithm>
#include <cmath>

namespace spectrae::ui {

float clamp_scroll(float offset, float max_scroll) noexcept {
  return std::isfinite(offset) ? std::clamp(offset, 0.0F, std::max(max_scroll, 0.0F)) : 0.0F;
}

float reveal_scroll(float offset, float max_scroll, ScrollSpan item, ScrollSpan view) noexcept {
  if (item.start < view.start || item.end - item.start > view.end - view.start) {
    offset += item.start - view.start;
  } else if (item.end > view.end) {
    offset += item.end - view.end;
  }
  return clamp_scroll(offset, max_scroll);
}

} // namespace spectrae::ui
