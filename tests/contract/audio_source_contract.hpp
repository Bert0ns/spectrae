#pragma once

#include "ports/i_audio_source.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstddef>
#include <span>
#include <vector>

namespace spectrae::contract {

// Shared contract for any IAudioSource adapter (MemoryAudioSource, WavFileSource, Pulse, WASAPI,
// Android). Verifies non-blocking reads, frame alignment, bounds safety, and finite samples.
inline void run_audio_source_contract(ports::IAudioSource& source) {
  const ports::AudioSourceInfo info = source.info();
  REQUIRE_FALSE(info.name.empty());
  REQUIRE(info.sample_rate > 0U);
  REQUIRE(info.channels > 0U);

  // Reading into an empty span must succeed and return 0.
  REQUIRE(source.read(std::span<float>{}) == 0U);

  // Reading into a buffer smaller than a single frame must return 0 (whole frames only).
  if (info.channels > 1U) {
    std::vector<float> sub_frame(info.channels - 1U, 0.0F);
    REQUIRE(source.read(sub_frame) == 0U);
  }

  // Requesting an unaligned sample count must return a whole multiple of channels <= buffer size.
  const std::size_t unaligned_size =
      static_cast<std::size_t>(info.channels) * 64U + (info.channels > 1U ? 1U : 0U);
  std::vector<float> buffer(unaligned_size, 0.0F);
  const std::size_t read_count = source.read(buffer);
  REQUIRE(read_count <= buffer.size());
  REQUIRE(read_count % info.channels == 0U);

  for (std::size_t i = 0; i < read_count; ++i) {
    REQUIRE(std::isfinite(buffer[i]));
  }
}

} // namespace spectrae::contract
