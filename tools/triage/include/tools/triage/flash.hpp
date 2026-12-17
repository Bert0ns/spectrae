#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

// Measures how often a rendered preset flashes, after the general and red flash thresholds of WCAG
// 2.2 (success criterion 2.3.1). No GL and no projectM, so it builds and tests on every platform.
//
// A low result is not a safety claim: real music, displays, and transitions differ from the test.
namespace spectrae::tools::triage {

// A pixel makes a transition when it swings far enough from its last peak or valley:
// - General: the relative luminance changes by at least 0.1, with the darker state below 0.8.
// - Red: to or from a saturated red, R / (R + G + B) >= 0.8, with the two states more than 0.2
//   apart in the CIE 1976 UCS diagram.
// Transitions count when a connected area of at least 25% of a 10 degree visual field makes them in
// the same direction within 50 ms. A flash is a pair of opposing transitions of the same area.
class FlashMeter {
public:
  FlashMeter(std::uint32_t width, std::uint32_t height, std::uint32_t frames_per_second = 60);

  // Tightly packed RGBA8, width x height; alpha is ignored. Throws std::invalid_argument for any
  // other size.
  void add_frame(std::span<const std::uint8_t> rgba);

  // Flashes in the worst one-second window so far.
  [[nodiscard]] int general() const {
    return general_.worst;
  }
  [[nodiscard]] int red() const {
    return red_.worst;
  }
  // The higher of the two.
  [[nodiscard]] int flashes_per_second() const;

  // Pixels that have to flash together to count.
  [[nodiscard]] std::size_t min_area() const {
    return min_area_;
  }

private:
  enum Direction : std::uint8_t { kUp, kDown };

  // Transitions of one direction: brighter or darker, to red or from red.
  struct Swing {
    std::vector<std::int64_t> last;                  // Frame of each pixel's newest transition.
    std::vector<std::uint8_t> open;                  // That transition has not been counted yet.
    std::vector<std::uint16_t> count;                // Counted transitions in the last second.
    std::vector<std::vector<std::uint32_t>> counted; // Pixels by transition frame, as a ring.
    bool changed = false;                            // A pixel made a transition this frame.
  };

  struct Tally {
    std::array<Swing, 2> swings;
    int worst = 0;
  };

  struct Chromaticity {
    float u = 0.0F;
    float v = 0.0F;
  };

  struct Pixel {
    // General: the lowest and highest luminance since the last transition.
    float low = 0.0F;
    float high = 0.0F;
    // Red: the state furthest from or, while `on_red`, closest to pure red since then.
    Chromaticity extreme{};
    bool on_red = false;
  };

  void init(Tally& tally) const;
  void add_transition(Tally& tally, Direction direction, std::size_t pixel) const;
  void update(Tally& tally);
  // Calls `visit(pixels)` for each 4-connected region of at least min_area_ pixels where
  // `in_mask(pixel)` holds. Returns true if there is one.
  template <typename InMask, typename Visit> bool for_large_regions(InMask in_mask, Visit visit);

  std::uint32_t width_;
  std::uint32_t height_;
  std::int64_t window_frames_;
  std::int64_t together_frames_; // Transitions this close in time happen together.
  std::size_t min_area_;
  std::int64_t frame_ = 0;
  std::vector<Pixel> pixels_;
  std::vector<std::uint8_t> visited_;
  std::vector<std::uint32_t> region_;
  Tally general_;
  Tally red_;
};

} // namespace spectrae::tools::triage
