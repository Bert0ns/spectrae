#include "app/frame_pacer.hpp"

#include <cmath>

namespace spectrae::app {
namespace {

// How far a refresh rate may be from a multiple of the limit and still count as one: 59.94 for 60.
constexpr double kRefreshTolerance = 0.02;
// Where the display itself runs at the limit, v-sync sets the pace. Sleeping to the same interval
// would drift against it and miss a refresh now and then, so the limiter aims slightly shorter and
// only acts when v-sync does not hold the loop back.
constexpr double kVsyncLeadsFactor = 0.97;

double interval_seconds(int fps, double refresh_hz) {
  const double limit = 1.0 / fps;
  if (!std::isfinite(refresh_hz) || refresh_hz <= 0.0) {
    return limit;
  }
  const double refreshes = std::round(refresh_hz * limit);
  if (refreshes < 1.0 || std::abs(refresh_hz * limit / refreshes - 1.0) > kRefreshTolerance) {
    return limit;
  }
  return refreshes == 1.0 ? kVsyncLeadsFactor / refresh_hz : refreshes / refresh_hz;
}

} // namespace

void FramePacer::set_limit(int fps, double refresh_hz) {
  const std::uint64_t interval =
      fps > 0 ? static_cast<std::uint64_t>(std::llround(interval_seconds(fps, refresh_hz) * 1e9))
              : 0U;
  if (interval != interval_ns_) {
    interval_ns_ = interval;
    started_ = false;
  }
}

std::uint64_t FramePacer::sleep_ns(std::uint64_t now_ns) {
  if (interval_ns_ == 0U) {
    return 0U;
  }
  if (!started_) {
    started_ = true;
    next_start_ns_ = now_ns;
    return 0U;
  }
  next_start_ns_ += interval_ns_;
  if (now_ns < next_start_ns_) {
    return next_start_ns_ - now_ns;
  }
  if (now_ns - next_start_ns_ >= interval_ns_) {
    next_start_ns_ = now_ns;
  }
  return 0U;
}

} // namespace spectrae::app
