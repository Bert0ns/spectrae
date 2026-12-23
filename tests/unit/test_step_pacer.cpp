#include "core/step_pacer.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <vector>

namespace spectrae {
namespace {

using core::StepPacer;
using core::StepPlan;

struct Pace {
  int steps = 0;
  int most = 0;           // Steps in one frame.
  double shown = 0.0;     // Animation steps the last frame is past the start.
  double unevenest = 0.0; // The furthest a frame moved from the average, in steps.
};

// Runs `frames` frames, the first of which are not looked at, and follows the picture on screen.
template <typename Delta> Pace run(StepPacer& pacer, int frames, Delta delta, int skip = 40) {
  Pace pace;
  double previous = 0.0;
  double start = 0.0;
  std::vector<double> moves;
  for (int i = 0; i < frames; ++i) {
    const StepPlan plan = pacer.advance(delta(i));
    pace.steps += plan.steps;
    const double shown = pace.steps - 1 + plan.blend;
    if (i == skip) {
      start = previous;
    }
    if (i >= skip) {
      pace.most = std::max(pace.most, plan.steps);
      moves.push_back(shown - previous);
    }
    previous = shown;
  }
  const double average = (previous - start) / static_cast<double>(moves.size());
  for (const double move : moves) {
    pace.unevenest = std::max(pace.unevenest, std::abs(move - average));
  }
  pace.shown = previous;
  return pace;
}

TEST_CASE("StepPacer runs 60 steps per second at any steady frame rate", "[core][step-pacer]") {
  for (const double fps : {30.0, 45.0, 50.0, 60.0, 72.0, 75.0, 90.0, 100.0, 120.0, 144.0, 165.0,
                           180.0, 240.0, 500.0, 1000.0}) {
    CAPTURE(fps);
    StepPacer pacer;
    const Pace pace = run(pacer, static_cast<int>(10.0 * fps), [&](int) { return 1.0 / fps; });
    CHECK(pace.shown == Catch::Approx(600.0).margin(2.0));
    CHECK(pace.unevenest < 1e-6);
    CHECK(pace.most <= StepPacer::kMaxSteps);
  }
}

TEST_CASE("StepPacer runs one whole step per frame at 60 fps", "[core][step-pacer]") {
  // 59.94 Hz, scheduling noise, and a 60 fps limit on a 144 Hz display, which gives frames of two
  // and three refreshes.
  const std::vector<double> noise{0.0, 1.1e-3, -0.9e-3, 0.4e-3, -1.4e-3, 0.8e-3};
  const std::vector<double> refreshes{2.0, 3.0, 2.0, 3.0, 2.0};
  const auto whole = [](auto delta) {
    StepPacer pacer;
    for (int i = 0; i < 5000; ++i) {
      const StepPlan plan = pacer.advance(delta(i));
      if (plan.steps != 1 || plan.blend != 1.0 || plan.interpolated ||
          plan.step_seconds != StepPacer::kStepSeconds) {
        return i;
      }
    }
    return -1;
  };
  CHECK(whole([](int) { return 1.0 / 60.0; }) == -1);
  CHECK(whole([](int) { return 1.001 / 60.0; }) == -1);
  CHECK(whole([&](int i) { return 1.0 / 60.0 + noise[static_cast<std::size_t>(i) % 6]; }) == -1);
  // A late frame now and then, up to a quarter of a second, is not made up for.
  CHECK(whole([](int i) { return i % 40 == 7 ? 0.25 : 1.0 / 60.0; }) == -1);

  StepPacer pacer; // The first frames cannot tell the pattern from 72 fps yet.
  const Pace pace =
      run(pacer, 1000, [&](int i) { return refreshes[static_cast<std::size_t>(i) % 5] / 144.0; });
  CHECK(pace.most == 1);
  CHECK(pace.unevenest < 1e-6);
}

TEST_CASE("StepPacer keeps the speed when a 120 fps limit does not divide the refresh rate",
          "[core][step-pacer]") {
  // Frames of one and two refreshes, 120 per second on average.
  for (const double hz : {144.0, 165.0, 180.0}) {
    CAPTURE(hz);
    StepPacer pacer;
    double seconds = 0.0;
    const Pace pace = run(pacer, 1200, [&](int i) {
      const double refreshes = std::floor((i + 1) * hz / 120.0) - std::floor(i * hz / 120.0);
      seconds += refreshes / hz;
      return refreshes / hz;
    });
    CHECK(pace.shown == Catch::Approx(60.0 * seconds).epsilon(0.01));
    CHECK(pace.unevenest < 1e-6);
  }
}

TEST_CASE("StepPacer moves evenly when frame times are not", "[core][step-pacer]") {
  for (const double fps : {30.0, 75.0, 120.0, 144.0, 180.0}) {
    CAPTURE(fps);
    StepPacer pacer;
    // Every frame up to 15% early or late.
    const Pace pace = run(pacer, 2000, [&](int i) {
      return (1.0 + 0.15 * std::sin(static_cast<double>(i) * 2.3)) / fps;
    });
    CHECK(pace.unevenest * fps / 60.0 < 0.05);
  }
}

TEST_CASE("StepPacer shows a whole number of evenly spaced parts at 120 and 180 fps",
          "[core][step-pacer]") {
  StepPacer pacer;
  CHECK(pacer.advance(1.0 / 180.0).blend == 1.0); // The first frame has nothing to mix with.
  for (int i = 0; i < 300; ++i) {
    const StepPlan plan = pacer.advance(1.0 / 180.0);
    CHECK(plan.interpolated);
    CHECK(plan.steps == (i % 3 == 0 ? 1 : 0));
    CHECK(plan.blend == Catch::Approx((i % 3 + 1) / 3.0));
  }
}

TEST_CASE("StepPacer caps the steps of a frame and stretches them instead", "[core][step-pacer]") {
  StepPacer pacer;
  StepPlan plan = pacer.advance(1.0 / 20.0);
  CHECK(plan.steps == 2);
  CHECK(plan.step_seconds == Catch::Approx(1.0 / 40.0));

  pacer.set_catch_up(false);
  for (const double fps : {30.0, 45.0}) {
    for (int i = 0; i < 40; ++i) {
      plan = pacer.advance(1.0 / fps);
      CHECK(plan.steps == 1);
      CHECK_FALSE(plan.interpolated);
    }
    CHECK(plan.step_seconds == Catch::Approx(1.0 / fps));
  }
  // Above 60 fps nothing needs to catch up.
  for (int i = 0; i < 40; ++i) {
    plan = pacer.advance(1.0 / 120.0);
  }
  CHECK(plan.interpolated);
  CHECK(plan.step_seconds == StepPacer::kStepSeconds);
}

TEST_CASE("StepPacer shows a new step alone after a restart", "[core][step-pacer]") {
  for (const double fps : {30.0, 60.0, 75.0, 120.0, 1000.0}) {
    CAPTURE(fps);
    StepPacer pacer;
    for (int i = 0; i < 37; ++i) {
      (void)pacer.advance(1.0 / fps);
    }
    pacer.restart();
    const StepPlan plan = pacer.advance(1.0 / fps);
    CHECK(plan.steps >= 1);
    CHECK(plan.blend == 1.0);
  }
}

TEST_CASE("StepPacer follows a change of the frame limit within half a second",
          "[core][step-pacer]") {
  StepPacer pacer;
  for (const double fps : {60.0, 30.0, 60.0, 120.0, 30.0}) {
    CAPTURE(fps);
    const Pace pace = run(
        pacer, static_cast<int>(fps), [&](int) { return 1.0 / fps; }, static_cast<int>(fps / 2));
    CHECK(pace.unevenest < 1e-6);
    CHECK(pace.shown == Catch::Approx(60.0).margin(12.0));
  }
}

TEST_CASE("StepPacer takes an unusable frame time as another frame at the same rate",
          "[core][step-pacer]") {
  StepPacer pacer;
  for (const double delta : {0.0, -1.0, std::numeric_limits<double>::quiet_NaN(),
                             std::numeric_limits<double>::infinity()}) {
    const StepPlan plan = pacer.advance(delta);
    CHECK(plan.steps == 1);
    CHECK(plan.blend == 1.0);
  }
  (void)pacer.advance(1.0 / 30.0);
  CHECK(pacer.advance(0.0).steps == 2);
}

} // namespace
} // namespace spectrae
