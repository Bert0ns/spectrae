#pragma once

#include "core/clock.hpp"

#include <cstdint>
#include <span>

namespace spectrae::ports {

// A rendered frame read back as tightly packed RGBA8 rows, top row first.
struct FrameImage {
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::span<const std::uint8_t> rgba;
};

// Consumer of rendered frames: golden-image capture, reactivity checks, or a video encoder.
class IFrameSink {
public:
  virtual ~IFrameSink() = default;

  virtual void consume(const core::FrameTime& time, const FrameImage& image) = 0;
};

} // namespace spectrae::ports
