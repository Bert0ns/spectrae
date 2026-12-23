#pragma once

#include <cstdint>

namespace spectrae::app {

// Paces a render loop to a frame limit. It only does the arithmetic: the host passes the time in
// and does the sleeping. Frames start on a fixed grid, so a sleep that ends a little late shortens
// the next one instead of lowering the rate. After a stall of a whole interval or more the grid
// starts again, so no burst of frames follows.
class FramePacer {
public:
  // `fps` 0 means no limit. `refresh_hz` is the refresh rate of a display that v-sync waits for, or
  // 0 without v-sync or when the rate is unknown. Call it before every sleep_ns(): it does nothing
  // while the pace stays the same.
  void set_limit(int fps, double refresh_hz);

  // How long to sleep, once a frame is presented, before the next one starts. `now_ns` is any
  // monotonic time.
  [[nodiscard]] std::uint64_t sleep_ns(std::uint64_t now_ns);

  // Time between two frames, 0 without a limit.
  [[nodiscard]] std::uint64_t interval_ns() const {
    return interval_ns_;
  }

private:
  std::uint64_t interval_ns_ = 0;
  std::uint64_t next_start_ns_ = 0;
  bool started_ = false;
};

} // namespace spectrae::app
