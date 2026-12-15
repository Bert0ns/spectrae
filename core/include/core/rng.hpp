#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>

namespace spectrae::core {

// SplitMix64 (Steele, Lea, Flood 2014). Small, fast, and identical on every platform, which is
// what deterministic preset scheduling and test fixtures need.
class SplitMix64 {
public:
  explicit constexpr SplitMix64(std::uint64_t seed = 0) : state_(seed) {}

  constexpr void seed(std::uint64_t value) {
    state_ = value;
  }

  constexpr std::uint64_t next_u64() {
    std::uint64_t z = (state_ += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
  }

  // Uniform in [0, 1): the top 24 bits fill a float mantissa exactly.
  constexpr float next_unit_float() {
    return static_cast<float>(next_u64() >> 40) * 0x1.0p-24F;
  }

  // Uniform in [0, bound) without modulo bias. Returns 0 when bound is 0.
  constexpr std::size_t next_index(std::size_t bound) {
    if (bound == 0) {
      return 0;
    }
    const auto range = static_cast<std::uint64_t>(bound);
    // 2^64 mod range: values below this would bias the low results.
    const std::uint64_t threshold = (std::numeric_limits<std::uint64_t>::max() - range + 1) % range;
    for (;;) {
      const std::uint64_t value = next_u64();
      if (value >= threshold) {
        return static_cast<std::size_t>(value % range);
      }
    }
  }

private:
  std::uint64_t state_;
};

} // namespace spectrae::core
