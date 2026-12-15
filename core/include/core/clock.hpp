#pragma once

#include <cstdint>

namespace spectrae::core {

// Time of one rendered frame. Always derived from an injected clock, never from the wall clock.
struct FrameTime {
  double seconds = 0.0;
  double delta_seconds = 0.0;
  std::uint64_t frame_index = 0;
};

// Advances time by a constant step per frame. `seconds` is computed from the frame index rather
// than accumulated, so long runs do not drift.
class FixedStepClock {
public:
  explicit FixedStepClock(double step_seconds = 1.0 / 60.0) : step_seconds_(step_seconds) {}

  [[nodiscard]] FrameTime current() const {
    return current_;
  }

  FrameTime advance() {
    const std::uint64_t index = current_.frame_index + 1;
    current_ = FrameTime{static_cast<double>(index) * step_seconds_, step_seconds_, index};
    return current_;
  }

  void reset() {
    current_ = FrameTime{};
  }

  [[nodiscard]] double step_seconds() const {
    return step_seconds_;
  }

private:
  double step_seconds_;
  FrameTime current_{};
};

} // namespace spectrae::core
