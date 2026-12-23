#pragma once

#include <array>
#include <cstddef>

namespace spectrae::core {

// What one displayed frame has to do, see StepPacer.
struct StepPlan {
  // Animation steps to run for this frame. 0 when the frame falls between two steps.
  int steps = 1;
  // Where the frame lies between the last two steps: 1 shows the newest, 0.5 the middle.
  double blend = 1.0;
  // Frames at this pace fall between steps, so the last two pictures are needed.
  bool interpolated = false;
  // The time one step stands for: StepPacer::kStepSeconds, or more when frames come too slowly.
  double step_seconds = 1.0 / 60.0;
};

// Turns the frame rate into animation steps of a fixed length, for a visual that feeds each picture
// into the next and so moves by a fixed amount per step. The steps come at 60 per second whatever
// the display does, and a frame between two of them shows a mix of both.
//
// Real frame times jitter. The pacer follows a smoothed rate instead of each frame's own time, and
// treats a rate close to 15 to 240 fps in whole ratios of 60 as exactly that, so a 59.94 Hz display
// or an uneven frame never doubles, drops, or blurs a step. A single late frame is not made up for.
class StepPacer {
public:
  static constexpr double kStepSeconds = 1.0 / 60.0;
  // Steps a frame may run. More would let frames that are slow because of their cost get slower.
  static constexpr int kMaxSteps = 2;

  // Whether a frame may run kMaxSteps, which keeps the speed below 60 fps, or only one.
  void set_catch_up(bool allowed) {
    max_steps_ = allowed ? kMaxSteps : 1;
  }

  // The next frame shows a new step alone. For a cut or a resize, where the last picture is of
  // something else or gone.
  void restart() {
    restart_ = true;
  }

  // Call once per displayed frame with the time since the last one. A time that is not positive and
  // finite counts as another frame at the same rate.
  StepPlan advance(double delta_seconds);

private:
  void add_delta(double seconds);
  // Steps per frame at the smoothed frame rate.
  [[nodiscard]] double steps_per_frame() const;

  static constexpr std::size_t kWindow = 16;
  std::array<double, kWindow> deltas_{};
  std::size_t count_ = 0;
  std::size_t next_ = 0;
  int max_steps_ = kMaxSteps;
  double locked_ = 0.0;   // The whole ratio in use, 0 for none.
  double position_ = 1.0; // In (0, 1], between the last two steps.
  bool restart_ = true;
};

} // namespace spectrae::core
