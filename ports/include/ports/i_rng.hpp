#pragma once

#include "core/rng.hpp"

#include <cstddef>
#include <cstdint>

namespace spectrae::ports {

class IRng {
public:
  virtual ~IRng() = default;

  virtual std::uint64_t next_u64() = 0;
  // Uniform in [0, 1).
  virtual float next_unit_float() = 0;
  // Uniform in [0, bound); 0 when bound is 0.
  virtual std::size_t next_index(std::size_t bound) = 0;
};

class DeterministicRng final : public IRng {
public:
  explicit DeterministicRng(std::uint64_t seed) : rng_(seed) {}

  std::uint64_t next_u64() override {
    return rng_.next_u64();
  }

  float next_unit_float() override {
    return rng_.next_unit_float();
  }

  std::size_t next_index(std::size_t bound) override {
    return rng_.next_index(bound);
  }

private:
  core::SplitMix64 rng_;
};

} // namespace spectrae::ports
