#include "adapters/audio_android/android_audio_source.hpp"
#include "adapters/audio_android/published_audio_source.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <memory>
#include <thread>

namespace spectrae {
namespace {

using adapters::audio_android::AndroidAudioSource;
using adapters::audio_android::PublishedAudioSource;

TEST_CASE("PublishedAudioSource keeps a withdrawn source alive for its reader",
          "[audio][android]") {
  PublishedAudioSource slot;
  REQUIRE(slot.get() == nullptr);

  auto source = std::make_shared<AndroidAudioSource>();
  const std::weak_ptr<AndroidAudioSource> alive = source;
  source->push_pcm_f32(std::array{0.25F, -0.25F});
  slot.publish(source);

  std::shared_ptr<AndroidAudioSource> reader = slot.get();
  slot.withdraw(source.get());
  source.reset();
  REQUIRE(slot.get() == nullptr);

  std::array<float, 2> out{};
  REQUIRE(reader->read(out) == 2U);
  REQUIRE(out == std::array{0.25F, -0.25F});
  reader.reset();
  REQUIRE(alive.expired());
}

TEST_CASE("PublishedAudioSource keeps the newer source when an older one is withdrawn",
          "[audio][android]") {
  PublishedAudioSource slot;
  const auto older = std::make_shared<AndroidAudioSource>();
  const auto newer = std::make_shared<AndroidAudioSource>();
  slot.publish(older);
  slot.publish(newer);
  REQUIRE(older.use_count() == 1);

  slot.withdraw(older.get());
  REQUIRE(slot.get() == newer);
  slot.withdraw(newer.get());
  REQUIRE(slot.get() == nullptr);
}

// The sanitizer presets are what make this test strict: a source freed under its reader is a
// use-after-free there.
TEST_CASE("PublishedAudioSource survives a destroy while another thread reads",
          "[audio][android]") {
  PublishedAudioSource slot;
  std::atomic<bool> stop{false};
  std::atomic<std::size_t> samples_read{0};

  std::thread reader([&] {
    std::array<float, 64> out{};
    while (!stop.load(std::memory_order_acquire)) {
      if (const auto source = slot.get()) {
        samples_read.fetch_add(source->read(out), std::memory_order_relaxed);
      }
    }
  });

  constexpr int kMinSources = 500;
  constexpr std::array<float, 64> kBlock{};
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
  for (int i = 0; (i < kMinSources || samples_read.load(std::memory_order_relaxed) == 0U) &&
                  std::chrono::steady_clock::now() < deadline;
       ++i) {
    auto source = std::make_shared<AndroidAudioSource>();
    slot.publish(source);
    for (int push = 0; push < 20; ++push) {
      source->push_pcm_f32(kBlock);
    }
    slot.withdraw(source.get());
  }
  stop.store(true, std::memory_order_release);
  reader.join();

  REQUIRE(samples_read.load() > 0U);
  REQUIRE(slot.get() == nullptr);
}

} // namespace
} // namespace spectrae
