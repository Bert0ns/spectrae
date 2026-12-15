#include "core/audio_ring_buffer.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <numeric>
#include <thread>
#include <vector>

namespace spectrae {
namespace {

std::vector<float> iota_samples(std::size_t count, float start) {
  std::vector<float> samples(count);
  std::iota(samples.begin(), samples.end(), start);
  return samples;
}

TEST_CASE("AudioRingBuffer rounds capacity up to a power of two", "[core][ring]") {
  REQUIRE(core::AudioRingBuffer(1).capacity() == 1);
  REQUIRE(core::AudioRingBuffer(5).capacity() == 8);
  REQUIRE(core::AudioRingBuffer(1024).capacity() == 1024);
  REQUIRE(core::AudioRingBuffer(0).capacity() == 1);
}

TEST_CASE("AudioRingBuffer supports partial push and pop", "[core][ring]") {
  core::AudioRingBuffer ring(8);
  const std::vector<float> in = iota_samples(5, 0.0F);
  REQUIRE(ring.push(in) == 5);
  REQUIRE(ring.available_read() == 5);
  REQUIRE(ring.available_write() == 3);

  std::array<float, 3> out{};
  REQUIRE(ring.pop(out) == 3);
  REQUIRE(out == std::array<float, 3>{0.0F, 1.0F, 2.0F});
  REQUIRE(ring.available_read() == 2);

  std::array<float, 8> rest{};
  REQUIRE(ring.pop(rest) == 2);
  REQUIRE(rest[0] == 3.0F);
  REQUIRE(rest[1] == 4.0F);
  REQUIRE(ring.pop(rest) == 0);
}

TEST_CASE("AudioRingBuffer wraps around the end of storage", "[core][ring]") {
  core::AudioRingBuffer ring(8);
  std::array<float, 8> out{};
  float next = 0.0F;
  float expected = 0.0F;
  // Chunks of 5 against capacity 8 hit every wrap offset.
  for (int round = 0; round < 20; ++round) {
    const std::vector<float> in = iota_samples(5, next);
    REQUIRE(ring.push(in) == 5);
    next += 5.0F;
    REQUIRE(ring.pop(std::span<float>(out).first(5)) == 5);
    for (std::size_t i = 0; i < 5; ++i) {
      REQUIRE(out[i] == expected);
      expected += 1.0F;
    }
  }
  REQUIRE(ring.dropped_samples() == 0);
}

TEST_CASE("AudioRingBuffer drops and counts overflow", "[core][ring]") {
  core::AudioRingBuffer ring(4);
  REQUIRE(ring.push(iota_samples(6, 0.0F)) == 4);
  REQUIRE(ring.dropped_samples() == 2);
  REQUIRE(ring.available_write() == 0);
  REQUIRE(ring.push(iota_samples(3, 10.0F)) == 0);
  REQUIRE(ring.dropped_samples() == 5);

  // The oldest samples survive; the overflow is what gets dropped.
  std::array<float, 4> out{};
  REQUIRE(ring.pop(out) == 4);
  REQUIRE(out == std::array<float, 4>{0.0F, 1.0F, 2.0F, 3.0F});

  ring.reset();
  REQUIRE(ring.dropped_samples() == 0);
  REQUIRE(ring.available_read() == 0);
  REQUIRE(ring.available_write() == 4);
}

TEST_CASE("AudioRingBuffer keeps order across a producer and a consumer thread",
          "[core][ring][concurrency]") {
  constexpr std::size_t kTotal = 200'000;
  core::AudioRingBuffer ring(256);
  std::vector<float> received;
  received.reserve(kTotal);

  std::thread producer([&ring] {
    std::array<float, 97> chunk{};
    std::size_t sent = 0;
    std::size_t step = 0;
    while (sent < kTotal) {
      // Vary chunk sizes so pushes straddle the wrap point at different offsets.
      const std::size_t want = std::min<std::size_t>(
          {1 + (step++ % chunk.size()), kTotal - sent, ring.available_write()});
      if (want == 0) {
        std::this_thread::yield();
        continue;
      }
      for (std::size_t i = 0; i < want; ++i) {
        chunk[i] = static_cast<float>(sent + i);
      }
      sent += ring.push(std::span<const float>(chunk).first(want));
    }
  });

  std::array<float, 61> out{};
  while (received.size() < kTotal) {
    const std::size_t count = ring.pop(out);
    if (count == 0) {
      std::this_thread::yield();
    }
    received.insert(received.end(), out.begin(), out.begin() + static_cast<std::ptrdiff_t>(count));
  }
  producer.join();

  REQUIRE(ring.dropped_samples() == 0);
  REQUIRE(ring.available_read() == 0);
  std::size_t mismatches = 0;
  for (std::size_t i = 0; i < kTotal; ++i) {
    mismatches += received[i] == static_cast<float>(i) ? 0 : 1;
  }
  REQUIRE(mismatches == 0);
}

} // namespace
} // namespace spectrae
