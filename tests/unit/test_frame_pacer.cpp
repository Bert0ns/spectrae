#include "app/frame_pacer.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <vector>

namespace spectrae {
namespace {

constexpr std::uint64_t kMs = 1'000'000U;

// Runs `frames` frames that each take `work_ns`, with sleeps that end `oversleep_ns` late, and
// returns when each one started.
std::vector<std::uint64_t> run(app::FramePacer& pacer, std::uint64_t& now, int frames,
                               std::uint64_t work_ns, std::uint64_t oversleep_ns = 0) {
  std::vector<std::uint64_t> starts;
  for (int i = 0; i < frames; ++i) {
    starts.push_back(now);
    now += work_ns;
    if (const std::uint64_t wait = pacer.sleep_ns(now); wait > 0U) {
      now += wait + oversleep_ns;
    }
  }
  return starts;
}

double mean_fps(const std::vector<std::uint64_t>& starts) {
  return static_cast<double>(starts.size() - 1U) * 1e9 /
         static_cast<double>(starts.back() - starts.front());
}

TEST_CASE("FramePacer without a limit never sleeps", "[app][pacer]") {
  app::FramePacer pacer;
  std::uint64_t now = 5U;
  CHECK(mean_fps(run(pacer, now, 100, kMs)) == Catch::Approx(1000.0));
  pacer.set_limit(0, 144.0);
  CHECK(mean_fps(run(pacer, now, 100, kMs)) == Catch::Approx(1000.0));
  CHECK(pacer.interval_ns() == 0U);
}

TEST_CASE("FramePacer keeps the limit at an even pace, late sleeps included", "[app][pacer]") {
  for (const int fps : {180, 120, 60, 30}) {
    CAPTURE(fps);
    app::FramePacer pacer;
    pacer.set_limit(fps, 0.0);
    std::uint64_t now = 123U;
    std::vector<std::uint64_t> starts = run(pacer, now, 602, 3U * kMs, kMs / 2U);
    starts.erase(starts.begin(), starts.begin() + 2); // The first frame only starts the grid.
    CHECK(mean_fps(starts) == Catch::Approx(fps).epsilon(0.001));
    for (std::size_t i = 1; i < starts.size(); ++i) {
      CHECK(static_cast<double>(starts[i] - starts[i - 1U]) ==
            Catch::Approx(1e9 / fps).margin(2.0));
    }
  }
}

TEST_CASE("FramePacer leaves a loop that is slower than the limit alone", "[app][pacer]") {
  app::FramePacer pacer;
  pacer.set_limit(60, 0.0);
  std::uint64_t now = 0U;
  CHECK(mean_fps(run(pacer, now, 200, 25U * kMs)) == Catch::Approx(40.0));
}

TEST_CASE("FramePacer does not catch up after a stall", "[app][pacer]") {
  app::FramePacer pacer;
  pacer.set_limit(60, 0.0);
  std::uint64_t now = 0U;
  run(pacer, now, 10, 2U * kMs);
  now += 700U * kMs;
  std::vector<std::uint64_t> starts = run(pacer, now, 62, 2U * kMs);
  // One frame ends the stall, and every later one waits its full time again.
  for (std::size_t i = 2; i < starts.size(); ++i) {
    CHECK(static_cast<double>(starts[i] - starts[i - 1U]) == Catch::Approx(1e9 / 60.0).margin(2.0));
  }
}

TEST_CASE("FramePacer matches its pace to the display v-sync waits for", "[app][pacer]") {
  const auto fps_for = [](int fps, double refresh_hz) {
    app::FramePacer pacer;
    pacer.set_limit(fps, refresh_hz);
    return 1e9 / static_cast<double>(pacer.interval_ns());
  };
  // A multiple of the limit: exactly every 2nd or 4th refresh.
  CHECK(fps_for(60, 120.0) == Catch::Approx(60.0));
  CHECK(fps_for(30, 120.0) == Catch::Approx(30.0));
  CHECK(fps_for(60, 119.88) == Catch::Approx(59.94));
  CHECK(fps_for(30, 59.94) == Catch::Approx(29.97));
  // Not a multiple: the limit itself.
  CHECK(fps_for(60, 144.0) == Catch::Approx(60.0));
  CHECK(fps_for(60, 90.0) == Catch::Approx(60.0));
  CHECK(fps_for(30, 144.0) == Catch::Approx(30.0));
  // The display is the limit, or slower: v-sync alone sets the pace.
  CHECK(fps_for(60, 60.0) == Catch::Approx(60.0 / 0.97));
  CHECK(fps_for(60, 59.94) == Catch::Approx(59.94 / 0.97));
  CHECK(fps_for(60, 24.0) == Catch::Approx(60.0));
  // Unknown.
  CHECK(fps_for(60, 0.0) == Catch::Approx(60.0));

  // 120 and 180 fps: slower displays leave the limit itself, so v-sync alone holds the loop.
  CHECK(fps_for(120, 60.0) == Catch::Approx(120.0));
  CHECK(fps_for(180, 60.0) == Catch::Approx(180.0));
  CHECK(fps_for(180, 120.0) == Catch::Approx(180.0));
  CHECK(fps_for(180, 144.0) == Catch::Approx(180.0));
  // The display runs at the limit.
  CHECK(fps_for(120, 120.0) == Catch::Approx(120.0 / 0.97));
  CHECK(fps_for(180, 180.0) == Catch::Approx(180.0 / 0.97));
  // Faster, and not a multiple.
  CHECK(fps_for(120, 144.0) == Catch::Approx(120.0));
  CHECK(fps_for(120, 180.0) == Catch::Approx(120.0));
}

TEST_CASE("120 and 180 fps never delay a loop that v-sync holds below the limit", "[app][pacer]") {
  for (const int fps : {180, 120}) {
    for (const double refresh_hz : {60.0, 120.0, 144.0, 180.0}) {
      if (refresh_hz > fps) {
        continue;
      }
      CAPTURE(fps, refresh_hz);
      app::FramePacer pacer;
      pacer.set_limit(fps, refresh_hz);
      std::uint64_t now = 0U;
      for (int i = 0; i < 1000; ++i) {
        now += static_cast<std::uint64_t>(1e9 / refresh_hz); // The swap returns at the refresh.
        CHECK(pacer.sleep_ns(now) == 0U);
      }
    }
  }
}

TEST_CASE("FramePacer never delays a loop that v-sync holds at the limit", "[app][pacer]") {
  app::FramePacer pacer;
  pacer.set_limit(60, 60.0);
  std::uint64_t now = 0U;
  for (int i = 0; i < 1000; ++i) {
    now += 16'666'667U; // The swap returns at the refresh.
    CHECK(pacer.sleep_ns(now) == 0U);
  }
}

// Which refresh each frame is shown at, for a loop that starts frames on the pacer's grid.
std::vector<std::uint64_t> refreshes_held(int fps, double refresh_hz) {
  app::FramePacer pacer;
  pacer.set_limit(fps, refresh_hz);
  std::uint64_t now = 0U;
  std::vector<std::uint64_t> shown;
  for (const std::uint64_t start : run(pacer, now, 602, 3U * kMs)) {
    shown.push_back(
        static_cast<std::uint64_t>(static_cast<double>(start + 3U * kMs) * refresh_hz * 1e-9) + 1U);
  }
  std::vector<std::uint64_t> held;
  for (std::size_t i = 2; i < shown.size(); ++i) {
    held.push_back(shown[i] - shown[i - 1U]);
  }
  return held;
}

TEST_CASE("60 fps on a 144 Hz display holds each frame for two or three refreshes",
          "[app][pacer]") {
  const std::vector<std::uint64_t> on_144 = refreshes_held(60, 144.0);
  CHECK(*std::min_element(on_144.begin(), on_144.end()) == 2U);
  CHECK(*std::max_element(on_144.begin(), on_144.end()) == 3U);
  const std::vector<std::uint64_t> on_120 = refreshes_held(60, 120.0);
  CHECK(std::all_of(on_120.begin(), on_120.end(), [](std::uint64_t held) { return held == 2U; }));
}

} // namespace
} // namespace spectrae
