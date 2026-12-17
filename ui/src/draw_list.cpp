#include "ui/draw_list.hpp"

#include <algorithm>

namespace spectrae::ui {

float animation_value(AnimationTag tag, const AnimationValues& values) noexcept {
  float value = 0.0F;
  switch (tag) {
  case AnimationTag::ChangeProgress:
    value = values.change_progress;
    break;
  }
  return value > 0.0F ? std::min(value, 1.0F) : 0.0F; // False for NaN.
}

} // namespace spectrae::ui
