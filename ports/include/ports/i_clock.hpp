#pragma once

#include "core/clock.hpp"

namespace spectrae::ports {

// Source of frame time. Hosts provide a real-time clock; tests and headless tools use FixedClock.
class IClock {
public:
  virtual ~IClock() = default;

  // Advances to the next frame and returns its time.
  virtual core::FrameTime tick() = 0;
};

class FixedClock final : public IClock {
public:
  explicit FixedClock(double step_seconds = 1.0 / 60.0) : clock_(step_seconds) {}

  core::FrameTime tick() override {
    return clock_.advance();
  }

private:
  core::FixedStepClock clock_;
};

} // namespace spectrae::ports
