#include "tools/triage/flash.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace spectrae::tools::triage {
namespace {

constexpr float kMinLuminanceChange = 0.1F;
constexpr float kMaxDarkerLuminance = 0.8F;
constexpr float kMinRedShare = 0.8F;
constexpr float kMinChromaticityChange = 0.2F;
constexpr double kTogetherSeconds = 0.05;

// WCAG estimates a 10 degree visual field as 341x256 pixels of a 1024 pixel wide screen.
constexpr double kMinAreaPerSquareWidth = 0.25 * (341.0 * 256.0) / (1024.0 * 1024.0);

// Added to every channel before a chromaticity is computed. Black has none, and without this the
// noise in an almost black picture would count as a change of color.
constexpr float kFlare = 0.01F;

// CIE 1976 u', v' of the sRGB red primary.
constexpr float kRedU = 0.4507F;
constexpr float kRedV = 0.5229F;

// Marks the end of the luminance range that a transition just left; see FlashMeter::add_frame().
constexpr float kNoLow = std::numeric_limits<float>::infinity();
constexpr float kNoHigh = -std::numeric_limits<float>::infinity();

constexpr std::int64_t kNever = std::numeric_limits<std::int64_t>::min() / 2;

struct Linear {
  float r = 0.0F;
  float g = 0.0F;
  float b = 0.0F;
};

std::array<float, 256> make_linear_table() {
  std::array<float, 256> table{};
  for (std::size_t i = 0; i < table.size(); ++i) {
    const double c = static_cast<double>(i) / 255.0;
    table[i] = static_cast<float>(c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4));
  }
  return table;
}

float luminance(const Linear& c) {
  return 0.2126F * c.r + 0.7152F * c.g + 0.0722F * c.b;
}

bool is_saturated_red(const Linear& c) {
  return c.r > 0.0F && c.r >= kMinRedShare * (c.r + c.g + c.b);
}

} // namespace

FlashMeter::FlashMeter(std::uint32_t width, std::uint32_t height, std::uint32_t frames_per_second)
    : width_(width), height_(height), window_frames_(frames_per_second),
      together_frames_(
          std::max<std::int64_t>(std::lround(frames_per_second * kTogetherSeconds), 1)),
      min_area_(static_cast<std::size_t>(
          std::ceil(kMinAreaPerSquareWidth * static_cast<double>(width) * width))) {
  if (width == 0 || height == 0 || frames_per_second == 0) {
    throw std::invalid_argument("FlashMeter needs a size and a frame rate");
  }
  const std::size_t count = static_cast<std::size_t>(width) * height;
  pixels_.resize(count);
  visited_.resize(count);
  init(general_);
  init(red_);
}

void FlashMeter::init(Tally& tally) const {
  for (Swing& swing : tally.swings) {
    swing.last.assign(pixels_.size(), kNever);
    swing.open.assign(pixels_.size(), 0);
    swing.count.assign(pixels_.size(), 0);
    swing.counted.resize(static_cast<std::size_t>(window_frames_));
  }
}

int FlashMeter::flashes_per_second() const {
  return std::max(general(), red());
}

void FlashMeter::add_frame(std::span<const std::uint8_t> rgba) {
  if (rgba.size() != pixels_.size() * 4) {
    throw std::invalid_argument("FlashMeter: frame size does not match");
  }
  static const std::array<float, 256> kLinear = make_linear_table();

  for (std::size_t i = 0; i < pixels_.size(); ++i) {
    const Linear color{kLinear[rgba[i * 4]], kLinear[rgba[i * 4 + 1]], kLinear[rgba[i * 4 + 2]]};
    const float y = luminance(color);
    const bool red = is_saturated_red(color);

    const Linear lit{color.r + kFlare, color.g + kFlare, color.b + kFlare};
    const float x = 0.4124F * lit.r + 0.3576F * lit.g + 0.1805F * lit.b;
    const float z = 0.0193F * lit.r + 0.1192F * lit.g + 0.9505F * lit.b;
    const float sum = x + 15.0F * luminance(lit) + 3.0F * z;
    const Chromaticity uv{4.0F * x / sum, 9.0F * luminance(lit) / sum};

    Pixel& pixel = pixels_[i];
    if (frame_ == 0) {
      pixel = {y, y, uv, red};
      continue;
    }

    // A transition forgets the end it came from, so the next one can only go the other way.
    if (y - pixel.low >= kMinLuminanceChange && pixel.low < kMaxDarkerLuminance) {
      add_transition(general_, kUp, i);
      pixel.low = kNoLow;
      pixel.high = y;
    } else if (pixel.high - y >= kMinLuminanceChange && y < kMaxDarkerLuminance) {
      add_transition(general_, kDown, i);
      pixel.low = y;
      pixel.high = kNoHigh;
    } else {
      pixel.low = pixel.low == kNoLow ? kNoLow : std::min(pixel.low, y);
      pixel.high = pixel.high == kNoHigh ? kNoHigh : std::max(pixel.high, y);
    }

    const auto red_distance = [](const Chromaticity& c) {
      return std::hypot(c.u - kRedU, c.v - kRedV);
    };
    const float change = std::hypot(uv.u - pixel.extreme.u, uv.v - pixel.extreme.v);
    if (change > kMinChromaticityChange && (pixel.on_red || red)) {
      add_transition(red_, pixel.on_red ? kDown : kUp, i);
      pixel.on_red = !pixel.on_red;
      pixel.extreme = uv;
    } else if (pixel.on_red ? red && red_distance(uv) < red_distance(pixel.extreme)
                            : red_distance(uv) > red_distance(pixel.extreme)) {
      pixel.extreme = uv;
    }
  }
  update(general_);
  update(red_);
  ++frame_;
}

void FlashMeter::add_transition(Tally& tally, Direction direction, std::size_t pixel) const {
  Swing& swing = tally.swings[direction];
  swing.last[pixel] = frame_;
  swing.open[pixel] = 1;
  swing.changed = true;
}

void FlashMeter::update(Tally& tally) {
  bool counted_any = false;
  for (Swing& swing : tally.swings) {
    const auto slot = [this](std::int64_t frame) {
      return static_cast<std::size_t>(frame % window_frames_);
    };
    for (const std::uint32_t pixel : swing.counted[slot(frame_)]) {
      --swing.count[pixel];
    }
    swing.counted[slot(frame_)].clear();

    if (!swing.changed) {
      continue;
    }
    swing.changed = false;
    for_large_regions(
        [&](std::size_t pixel) { return frame_ - swing.last[pixel] < together_frames_; },
        [&](std::span<const std::uint32_t> region) {
          for (const std::uint32_t pixel : region) {
            if (swing.open[pixel] != 0) {
              swing.open[pixel] = 0;
              ++swing.count[pixel];
              swing.counted[slot(swing.last[pixel])].push_back(pixel);
              counted_any = true;
            }
          }
        });
  }
  if (!counted_any) {
    return;
  }
  const Swing& up = tally.swings[kUp];
  const Swing& down = tally.swings[kDown];
  while (for_large_regions(
      [&](std::size_t pixel) { return std::min(up.count[pixel], down.count[pixel]) > tally.worst; },
      [](std::span<const std::uint32_t>) {})) {
    ++tally.worst;
  }
}

template <typename InMask, typename Visit>
bool FlashMeter::for_large_regions(InMask in_mask, Visit visit) {
  std::size_t in_mask_count = 0;
  for (std::size_t i = 0; i < pixels_.size(); ++i) {
    const bool in = in_mask(i);
    visited_[i] = in ? 0 : 1;
    in_mask_count += in ? 1 : 0;
  }
  if (in_mask_count < min_area_) {
    return false;
  }
  bool found = false;
  for (std::size_t start = 0; start < pixels_.size(); ++start) {
    if (visited_[start] != 0) {
      continue;
    }
    region_.assign(1, static_cast<std::uint32_t>(start));
    visited_[start] = 1;
    const auto visit_neighbor = [this](std::size_t pixel) {
      if (visited_[pixel] == 0) {
        visited_[pixel] = 1;
        region_.push_back(static_cast<std::uint32_t>(pixel));
      }
    };
    for (std::size_t next = 0; next < region_.size(); ++next) {
      const std::size_t pixel = region_[next];
      const std::size_t column = pixel % width_;
      if (column > 0) {
        visit_neighbor(pixel - 1);
      }
      if (column + 1 < width_) {
        visit_neighbor(pixel + 1);
      }
      if (pixel >= width_) {
        visit_neighbor(pixel - width_);
      }
      if (pixel + width_ < pixels_.size()) {
        visit_neighbor(pixel + width_);
      }
    }
    if (region_.size() >= min_area_) {
      found = true;
      visit(std::span<const std::uint32_t>(region_));
    }
  }
  return found;
}

} // namespace spectrae::tools::triage
