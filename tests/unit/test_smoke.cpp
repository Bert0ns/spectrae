#include <catch2/catch_test_macros.hpp>

#include <array>
#include <concepts>
#include <cstdint>
#include <span>

namespace spectrae {
namespace {

template <typename T>
concept SampleScalar = std::floating_point<T>;

template <SampleScalar T> constexpr T sum_energy(std::span<const T> samples) {
  T total{};
  for (const T sample : samples) {
    total += sample * sample;
  }
  return total;
}

} // namespace

TEST_CASE("C++20 and Catch2 smoke test", "[smoke]") {
  constexpr std::array<float, 4> kSamples{0.5F, -0.5F, 0.5F, -0.5F};
  constexpr float kEnergy = sum_energy(std::span<const float>{kSamples});
  static_assert(kEnergy == 1.0F);

  REQUIRE(kEnergy == 1.0F);
  REQUIRE(sizeof(std::uint32_t) == 4);
}

} // namespace spectrae
