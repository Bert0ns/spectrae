#include "audio_source_contract.hpp"

#include "adapters/audio_pulse/pulse_audio_source.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace spectrae {
namespace {

using adapters::audio_pulse::IPulseStream;
using adapters::audio_pulse::PulseAudioConfig;
using adapters::audio_pulse::PulseAudioSource;

class ContractFakePulseStream final : public IPulseStream {
public:
  explicit ContractFakePulseStream(std::vector<float> initial_samples) {
    if (!initial_samples.empty()) {
      chunks_.push_back(std::move(initial_samples));
    }
  }

  std::optional<std::size_t> read(std::span<float> out, std::string& /*error_message*/) override {
    std::unique_lock<std::mutex> lock(mutex_);
    cv_.wait(lock, [this] { return stop_requested_ || !chunks_.empty(); });
    if (stop_requested_) {
      return 0;
    }
    std::vector<float> next = std::move(chunks_.front());
    chunks_.pop_front();
    const std::size_t count = std::min(out.size(), next.size());
    std::copy_n(next.begin(), count, out.begin());
    if (next.size() > count) {
      chunks_.emplace_front(next.begin() + static_cast<std::ptrdiff_t>(count), next.end());
    }
    return count;
  }

  void request_stop() override {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      stop_requested_ = true;
    }
    cv_.notify_all();
  }

private:
  std::mutex mutex_;
  std::condition_variable cv_;
  std::deque<std::vector<float>> chunks_;
  bool stop_requested_ = false;
};

bool wait_for_samples(const PulseAudioSource& source, std::uint64_t expected) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(2000);
  while (std::chrono::steady_clock::now() < deadline) {
    if (source.stats().samples_captured >= expected) {
      return true;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  return source.stats().samples_captured >= expected;
}

TEST_CASE("PulseAudioSource satisfies the IAudioSource contract with stereo PCM",
          "[contract][audio]") {
  std::vector<float> samples(512U);
  for (std::size_t i = 0; i < samples.size(); ++i) {
    samples[i] = std::sin(static_cast<float>(i) * 0.03F) * 0.5F;
  }
  samples[7] = std::numeric_limits<float>::quiet_NaN();

  PulseAudioConfig cfg;
  cfg.channels = 2U;
  cfg.chunk_frames = 256U;
  cfg.ring_buffer_frames = 1024U;
  cfg.max_backlog_frames = 0U;

  PulseAudioSource source(std::make_unique<ContractFakePulseStream>(std::move(samples)), cfg);
  REQUIRE(wait_for_samples(source, 512U));
  contract::run_audio_source_contract(source);
}

TEST_CASE("PulseAudioSource satisfies the IAudioSource contract when empty or multi-channel",
          "[contract][audio]") {
  PulseAudioConfig empty_cfg;
  empty_cfg.channels = 2U;
  PulseAudioSource empty_source(std::make_unique<ContractFakePulseStream>(std::vector<float>{}),
                                empty_cfg);
  contract::run_audio_source_contract(empty_source);

  // 3-channel non-power-of-two layout still honors whole-frame alignment in the ring buffer.
  std::vector<float> tri_samples(300U, 0.25F);
  PulseAudioConfig tri_cfg;
  tri_cfg.channels = 3U;
  tri_cfg.chunk_frames = 100U;
  tri_cfg.ring_buffer_frames = 256U;
  tri_cfg.max_backlog_frames = 0U;
  PulseAudioSource tri_source(std::make_unique<ContractFakePulseStream>(std::move(tri_samples)),
                              tri_cfg);
  REQUIRE(wait_for_samples(tri_source, 300U));
  contract::run_audio_source_contract(tri_source);
}

} // namespace
} // namespace spectrae
