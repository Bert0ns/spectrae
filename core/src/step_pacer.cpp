#include "core/step_pacer.hpp"

#include <algorithm>
#include <cmath>

namespace spectrae::core {
namespace {

// Steps per frame at 240, 180, 120, 60, 30, 20, and 15 fps.
constexpr std::array<double, 7> kWholeRatios{0.25, 1.0 / 3.0, 0.5, 1.0, 2.0, 3.0, 4.0};
// How close to one of them the rate has to come, and how far it may then stray.
constexpr double kLockTolerance = 0.05;
constexpr double kUnlockTolerance = 0.08;
// Frame times count as uneven up to this ratio to the median, and as a stall beyond it.
constexpr double kMaxUneven = 2.1;
constexpr double kMinDelta = 1e-3;
constexpr double kMaxDelta = 1.0;
constexpr double kEpsilon = 1e-6;

} // namespace

void StepPacer::add_delta(double seconds) {
  deltas_[next_] = std::clamp(seconds, kMinDelta, kMaxDelta);
  next_ = (next_ + 1) % kWindow;
  count_ = std::min(count_ + 1, kWindow);
}

double StepPacer::steps_per_frame() const {
  if (count_ == 0) {
    return 1.0;
  }
  std::array<double, kWindow> sorted = deltas_;
  const auto middle = sorted.begin() + static_cast<std::ptrdiff_t>(count_ / 2);
  std::nth_element(sorted.begin(), middle, sorted.begin() + static_cast<std::ptrdiff_t>(count_));
  // A mean, because a limit that does not divide the refresh rate gives uneven frames: 1 and 2
  // refreshes for 120 fps at 144 Hz. A stall counts as an ordinary frame.
  const double median = *middle;
  double sum = 0.0;
  for (std::size_t i = 0; i < count_; ++i) {
    const bool usual = deltas_[i] > median / kMaxUneven && deltas_[i] < median * kMaxUneven;
    sum += usual ? deltas_[i] : median;
  }
  return sum / static_cast<double>(count_) / kStepSeconds;
}

StepPlan StepPacer::advance(double delta_seconds) {
  if (std::isfinite(delta_seconds) && delta_seconds > 0.0) {
    add_delta(delta_seconds);
  }
  double ratio = steps_per_frame();
  const auto is_near = [ratio](double whole, double tolerance) {
    return std::abs(ratio / whole - 1.0) <= tolerance;
  };
  if (locked_ == 0.0 || !is_near(locked_, kUnlockTolerance)) {
    const auto whole = std::ranges::find_if(
        kWholeRatios, [&](double candidate) { return is_near(candidate, kLockTolerance); });
    locked_ = whole != kWholeRatios.end() ? *whole : 0.0;
  }
  if (locked_ != 0.0) {
    ratio = locked_;
  }

  StepPlan plan;
  bool whole_steps = locked_ >= 1.0;
  if (ratio > max_steps_) {
    plan.step_seconds = kStepSeconds * ratio / max_steps_;
    ratio = max_steps_;
    whole_steps = true;
  }
  plan.interpolated = !whole_steps;
  if (whole_steps) {
    plan.steps = static_cast<int>(std::lround(ratio));
    position_ = 1.0;
  } else {
    double position = position_ + ratio;
    if (locked_ != 0.0) { // Land on the newest step itself, not just before or after it.
      position = std::round(position / ratio) * ratio;
    }
    plan.steps = static_cast<int>(std::ceil(position - kEpsilon)) - 1;
    position_ = std::clamp(position - plan.steps, kEpsilon, 1.0);
  }
  if (restart_) {
    restart_ = false;
    plan.steps = std::max(plan.steps, 1);
    position_ = 1.0;
  }
  plan.blend = position_ > 1.0 - kEpsilon ? 1.0 : position_;
  return plan;
}

} // namespace spectrae::core
