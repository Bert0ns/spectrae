#include "adapters/audio_pulse/pulse_audio_source.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstddef>
#include <cstdlib>
#include <deque>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

namespace spectrae {
namespace {

using adapters::audio_pulse::IPulseStream;
using adapters::audio_pulse::kDefaultMonitorDevice;
using adapters::audio_pulse::PulseAudioConfig;
using adapters::audio_pulse::PulseAudioSource;
using adapters::audio_pulse::PulseAudioStats;
using adapters::audio_pulse::PulseOpenResult;

struct StreamError {
  std::string message;
};

struct StreamEof {};

using StreamItem = std::variant<std::vector<float>, StreamError, StreamEof>;

class FakePulseStream final : public IPulseStream {
public:
  void push_samples(std::vector<float> samples) {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      queue_.emplace_back(std::move(samples));
    }
    cv_.notify_all();
  }

  void push_error(std::string message) {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      queue_.emplace_back(StreamError{std::move(message)});
    }
    cv_.notify_all();
  }

  void push_eof() {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      queue_.emplace_back(StreamEof{});
    }
    cv_.notify_all();
  }

  [[nodiscard]] std::size_t read_calls() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return read_calls_;
  }

  bool wait_for_read_calls(std::size_t target,
                           std::chrono::milliseconds timeout = std::chrono::milliseconds(2000)) {
    std::unique_lock<std::mutex> lock(mutex_);
    return cv_.wait_for(lock, timeout, [this, target] { return read_calls_ >= target; });
  }

  std::optional<std::size_t> read(std::span<float> out, std::string& error_message) override {
    std::unique_lock<std::mutex> lock(mutex_);
    ++read_calls_;
    cv_.notify_all();

    cv_.wait(lock, [this] { return stop_requested_ || !queue_.empty(); });
    if (stop_requested_) {
      return 0;
    }

    StreamItem item = std::move(queue_.front());
    queue_.pop_front();
    if (std::holds_alternative<StreamEof>(item)) {
      return 0;
    }
    if (std::holds_alternative<StreamError>(item)) {
      error_message = std::get<StreamError>(item).message;
      return std::nullopt;
    }

    const auto& src = std::get<std::vector<float>>(item);
    const std::size_t count = std::min(out.size(), src.size());
    std::copy_n(src.begin(), count, out.begin());
    if (src.size() > count) {
      queue_.emplace_front(
          std::vector<float>(src.begin() + static_cast<std::ptrdiff_t>(count), src.end()));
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

  void prepare_start() override {
    std::lock_guard<std::mutex> lock(mutex_);
    stop_requested_ = false;
  }

private:
  mutable std::mutex mutex_;
  std::condition_variable cv_;
  std::deque<StreamItem> queue_;
  bool stop_requested_ = false;
  std::size_t read_calls_ = 0;
};

bool wait_until_captured(const PulseAudioSource& source, std::uint64_t min_samples,
                         std::chrono::milliseconds timeout = std::chrono::milliseconds(2000)) {
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  while (std::chrono::steady_clock::now() < deadline) {
    if (source.stats().samples_captured >= min_samples) {
      return true;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  return source.stats().samples_captured >= min_samples;
}

bool wait_until_stopped(const PulseAudioSource& source,
                        std::chrono::milliseconds timeout = std::chrono::milliseconds(2000)) {
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  while (std::chrono::steady_clock::now() < deadline) {
    if (!source.is_running()) {
      return true;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  return !source.is_running();
}

TEST_CASE("PulseAudioSource defaults to @DEFAULT_MONITOR@ and preserves explicit device",
          "[audio][pulse]") {
  {
    auto stream = std::make_unique<FakePulseStream>();
    PulseAudioSource source(std::move(stream));
    const ports::AudioSourceInfo info = source.info();
    REQUIRE(info.name == kDefaultMonitorDevice);
    REQUIRE(info.sample_rate == 48000U);
    REQUIRE(info.channels == 2U);
  }

  {
    auto stream = std::make_unique<FakePulseStream>();
    PulseAudioConfig cfg;
    cfg.device.clear();
    cfg.sample_rate = 44100U;
    cfg.channels = 1U;
    PulseAudioSource source(std::move(stream), cfg, false);
    const ports::AudioSourceInfo info = source.info();
    REQUIRE(info.name == kDefaultMonitorDevice);
    REQUIRE(info.sample_rate == 44100U);
    REQUIRE(info.channels == 1U);
  }

  {
    auto stream = std::make_unique<FakePulseStream>();
    PulseAudioConfig cfg;
    cfg.device = "alsa_output.pci-0000_00_1f.3.analog-stereo.monitor";
    PulseAudioSource source(std::move(stream), cfg, false);
    REQUIRE(source.info().name == cfg.device);
  }
}

TEST_CASE("PulseAudioSource capture thread feeds ring buffer and read() never blocks",
          "[audio][pulse]") {
  auto owned_stream = std::make_unique<FakePulseStream>();
  FakePulseStream* fake = owned_stream.get();

  PulseAudioConfig cfg;
  cfg.sample_rate = 48000U;
  cfg.channels = 2U;
  cfg.chunk_frames = 4U;
  cfg.ring_buffer_frames = 64U;

  PulseAudioSource source(std::move(owned_stream), cfg);
  REQUIRE(source.is_running());

  // While the capture thread is blocked waiting on FakePulseStream::read(), consumer read() must
  // return immediately with 0 samples and count an underrun.
  REQUIRE(fake->wait_for_read_calls(1U));
  std::vector<float> out(8U, -1.0F);
  REQUIRE(source.read(out) == 0U);
  REQUIRE(source.stats().underruns == 1U);

  // Empty and sub-frame spans return 0 without incrementing underruns.
  REQUIRE(source.read(std::span<float>{}) == 0U);
  std::vector<float> sub_frame(1U, 0.0F);
  REQUIRE(source.read(sub_frame) == 0U);
  REQUIRE(source.stats().underruns == 1U);

  // Feed 8 stereo samples (4 frames).
  fake->push_samples({0.1F, -0.1F, 0.2F, -0.2F, 0.3F, -0.3F, 0.4F, -0.4F});
  REQUIRE(wait_until_captured(source, 8U));

  // Requesting an unaligned span (5 floats for stereo) reads 2 frames (4 samples).
  std::vector<float> unaligned(5U, 0.0F);
  REQUIRE(source.read(unaligned) == 4U);
  REQUIRE(unaligned[0] == 0.1F);
  REQUIRE(unaligned[1] == -0.1F);
  REQUIRE(unaligned[2] == 0.2F);
  REQUIRE(unaligned[3] == -0.2F);

  // Partial read (4 available when 8 requested) reads 4 and records an underrun.
  REQUIRE(source.read(out) == 4U);
  REQUIRE(out[0] == 0.3F);
  REQUIRE(out[1] == -0.3F);
  REQUIRE(out[2] == 0.4F);
  REQUIRE(out[3] == -0.4F);
  REQUIRE(source.stats().underruns == 2U);
  REQUIRE(source.stats().samples_read == 8U);
  REQUIRE(source.stats().frames_captured == 4U);
}

TEST_CASE("PulseAudioSource counts ring-buffer overruns and preserves oldest whole frames",
          "[audio][pulse]") {
  auto owned_stream = std::make_unique<FakePulseStream>();
  FakePulseStream* fake = owned_stream.get();

  PulseAudioConfig cfg;
  cfg.channels = 2U;
  cfg.chunk_frames = 4U;       // 8 samples per chunk
  cfg.ring_buffer_frames = 8U; // 16 samples capacity

  PulseAudioSource source(std::move(owned_stream), cfg);

  // Push 4 chunks = 32 samples into a 16-sample ring buffer before reading.
  for (int c = 0; c < 4; ++c) {
    std::vector<float> chunk(8U);
    for (std::size_t i = 0; i < chunk.size(); ++i) {
      chunk[i] = static_cast<float>(c * 8 + static_cast<int>(i));
    }
    fake->push_samples(std::move(chunk));
  }
  fake->push_eof();
  REQUIRE(wait_until_stopped(source));

  const PulseAudioStats st = source.stats();
  REQUIRE(st.samples_captured == 16U);
  REQUIRE(st.overruns >= 2U);
  REQUIRE(st.dropped_samples == 16U);
  REQUIRE(st.dropped_frames == 8U);
  REQUIRE(st.stale_dropped_frames == 0U);

  std::vector<float> out(32U, -1.0F);
  const std::size_t got = source.read(out);
  REQUIRE(got == 16U);
  for (std::size_t i = 0; i < got; ++i) {
    REQUIRE(out[i] == static_cast<float>(i));
  }
}

TEST_CASE("PulseAudioSource bounds backlog latency and discards oldest stale frames",
          "[audio][pulse]") {
  {
    auto owned_stream = std::make_unique<FakePulseStream>();
    FakePulseStream* fake = owned_stream.get();

    PulseAudioConfig cfg;
    cfg.channels = 2U;
    cfg.chunk_frames = 8U;
    cfg.ring_buffer_frames = 128U;
    cfg.max_backlog_frames = 16U;

    PulseAudioSource source(std::move(owned_stream), cfg);

    // Pre-buffer 64 stereo frames (128 samples) before the consumer calls read().
    std::vector<float> samples(64U * 2U);
    for (std::size_t i = 0; i < samples.size(); ++i) {
      samples[i] = static_cast<float>(i);
    }
    fake->push_samples(std::move(samples));
    REQUIRE(wait_until_captured(source, 128U));

    // Requesting 8 frames keeps max(8, 16) = 16 frames, discarding the oldest 48 frames (96
    // floats).
    std::vector<float> first(16U, -1.0F);
    REQUIRE(source.read(first) == 16U);
    for (std::size_t i = 0; i < first.size(); ++i) {
      REQUIRE(first[i] == static_cast<float>(96U + i));
    }

    const PulseAudioStats st = source.stats();
    REQUIRE(st.stale_dropped_frames == 48U);
    REQUIRE(st.dropped_frames == 48U);
    REQUIRE(st.dropped_samples == 96U);
    REQUIRE(st.overruns == 0U);
    REQUIRE(st.underruns == 0U);

    // Reading the remaining 8 buffered frames yields frames 56..63 without extra discards.
    std::vector<float> second(16U, -1.0F);
    REQUIRE(source.read(second) == 16U);
    for (std::size_t i = 0; i < second.size(); ++i) {
      REQUIRE(second[i] == static_cast<float>(112U + i));
    }
    REQUIRE(source.stats().stale_dropped_frames == 48U);
  }

  {
    // When requested_frames exceeds max_backlog_frames, keep_frames honors requested_frames so the
    // read completes without an underrun.
    auto owned_stream = std::make_unique<FakePulseStream>();
    FakePulseStream* fake = owned_stream.get();

    PulseAudioConfig cfg;
    cfg.channels = 2U;
    cfg.chunk_frames = 8U;
    cfg.ring_buffer_frames = 64U;
    cfg.max_backlog_frames = 4U;

    PulseAudioSource source(std::move(owned_stream), cfg);

    std::vector<float> samples(32U * 2U);
    for (std::size_t i = 0; i < samples.size(); ++i) {
      samples[i] = static_cast<float>(i);
    }
    fake->push_samples(std::move(samples));
    REQUIRE(wait_until_captured(source, 64U));

    std::vector<float> out(24U, -1.0F); // 12 frames > max_backlog_frames (4)
    REQUIRE(source.read(out) == 24U);
    for (std::size_t i = 0; i < out.size(); ++i) {
      REQUIRE(out[i] == static_cast<float>(40U + i));
    }
    const PulseAudioStats st = source.stats();
    REQUIRE(st.stale_dropped_frames == 20U);
    REQUIRE(st.dropped_frames == 20U);
    REQUIRE(st.underruns == 0U);
  }
}

TEST_CASE("PulseAudioSource max_backlog_frames = 0 preserves lossless FIFO reads",
          "[audio][pulse]") {
  auto owned_stream = std::make_unique<FakePulseStream>();
  FakePulseStream* fake = owned_stream.get();

  PulseAudioConfig cfg;
  cfg.channels = 2U;
  cfg.chunk_frames = 8U;
  cfg.ring_buffer_frames = 128U;
  cfg.max_backlog_frames = 0U;

  PulseAudioSource source(std::move(owned_stream), cfg);

  std::vector<float> samples(64U * 2U);
  for (std::size_t i = 0; i < samples.size(); ++i) {
    samples[i] = static_cast<float>(i);
  }
  fake->push_samples(std::move(samples));
  REQUIRE(wait_until_captured(source, 128U));

  for (std::size_t chunk = 0; chunk < 8U; ++chunk) {
    std::vector<float> out(16U, -1.0F);
    REQUIRE(source.read(out) == 16U);
    for (std::size_t i = 0; i < out.size(); ++i) {
      REQUIRE(out[i] == static_cast<float>(chunk * 16U + i));
    }
  }

  const PulseAudioStats st = source.stats();
  REQUIRE(st.stale_dropped_frames == 0U);
  REQUIRE(st.dropped_frames == 0U);
  REQUIRE(st.dropped_samples == 0U);
}

TEST_CASE("PulseAudioSource sanitizes non-finite PCM samples to zero", "[audio][pulse]") {
  auto owned_stream = std::make_unique<FakePulseStream>();
  FakePulseStream* fake = owned_stream.get();

  PulseAudioConfig cfg;
  cfg.channels = 2U;
  cfg.chunk_frames = 4U;

  PulseAudioSource source(std::move(owned_stream), cfg);

  const float nan_val = std::numeric_limits<float>::quiet_NaN();
  const float inf_val = std::numeric_limits<float>::infinity();
  fake->push_samples({0.25F, nan_val, inf_val, -0.5F, -inf_val, 0.75F, 0.5F, -0.25F});
  REQUIRE(wait_until_captured(source, 8U));

  std::vector<float> out(8U, -99.0F);
  REQUIRE(source.read(out) == 8U);
  for (float sample : out) {
    REQUIRE(std::isfinite(sample));
  }
  REQUIRE(out == std::vector<float>{0.25F, 0.0F, 0.0F, -0.5F, 0.0F, 0.75F, 0.5F, -0.25F});
  REQUIRE(source.stats().sanitized_samples == 3U);
}

TEST_CASE("PulseAudioSource supports clean stop, idempotent calls, and restart", "[audio][pulse]") {
  auto owned_stream = std::make_unique<FakePulseStream>();
  FakePulseStream* fake = owned_stream.get();

  PulseAudioConfig cfg;
  cfg.channels = 2U;
  cfg.chunk_frames = 2U;

  PulseAudioSource source(std::move(owned_stream), cfg, /*auto_start=*/false);
  REQUIRE_FALSE(source.is_running());

  REQUIRE(source.start());
  REQUIRE(source.start()); // Idempotent.
  REQUIRE(source.is_running());

  fake->push_samples({0.1F, 0.2F, 0.3F, 0.4F});
  REQUIRE(wait_until_captured(source, 4U));
  REQUIRE(fake->wait_for_read_calls(2U));

  source.stop();
  source.stop(); // Idempotent.
  REQUIRE_FALSE(source.is_running());

  std::vector<float> first(4U, 0.0F);
  REQUIRE(source.read(first) == 4U);
  REQUIRE(first == std::vector<float>{0.1F, 0.2F, 0.3F, 0.4F});

  // Restart on the same stream and verify capture resumes cleanly.
  fake->push_samples({0.5F, 0.6F, 0.7F, 0.8F});
  REQUIRE(source.start());
  REQUIRE(wait_until_captured(source, 8U));
  source.stop();

  std::vector<float> second(4U, 0.0F);
  REQUIRE(source.read(second) == 4U);
  REQUIRE(second == std::vector<float>{0.5F, 0.6F, 0.7F, 0.8F});
}

TEST_CASE("PulseAudioSource propagates backend read errors and handles null stream",
          "[audio][pulse]") {
  {
    PulseAudioSource empty(nullptr);
    REQUIRE_FALSE(empty.is_running());
    REQUIRE_FALSE(empty.start());
    REQUIRE_FALSE(empty.last_error().empty());
    std::vector<float> out(4U, 0.0F);
    REQUIRE(empty.read(out) == 0U);
  }

  {
    auto owned_stream = std::make_unique<FakePulseStream>();
    FakePulseStream* fake = owned_stream.get();
    PulseAudioSource source(std::move(owned_stream));
    fake->push_error("stream disconnected");
    REQUIRE(wait_until_stopped(source));
    REQUIRE(source.last_error() == "stream disconnected");
  }
}

TEST_CASE("PulseAudioSource::create_live validates config and handles backend availability",
          "[audio][pulse]") {
  PulseAudioConfig bad_rate;
  bad_rate.sample_rate = 0U;
  PulseOpenResult bad_rate_res = PulseAudioSource::create_live(bad_rate);
  REQUIRE_FALSE(bad_rate_res);
  REQUIRE_FALSE(bad_rate_res.error.empty());

  PulseAudioConfig bad_channels;
  bad_channels.channels = 0U;
  PulseOpenResult bad_ch_res = PulseAudioSource::create_live(bad_channels);
  REQUIRE_FALSE(bad_ch_res);
  REQUIRE_FALSE(bad_ch_res.error.empty());

  PulseAudioConfig bad_device;
  bad_device.device = "spectrae_nonexistent_pulse_device_xyz";
  PulseOpenResult bad_dev_res = PulseAudioSource::create_live(bad_device);
  REQUIRE_FALSE(bad_dev_res);
  REQUIRE_FALSE(bad_dev_res.error.empty());
  if (!PulseAudioSource::is_live_backend_available()) {
    REQUIRE(bad_dev_res.error.find("libpulse-simple") != std::string::npos);
  }

  const char* run_live_env = std::getenv("SPECTRAE_RUN_LIVE_PULSE_TEST");
  if (run_live_env != nullptr && std::string_view(run_live_env) == "1") {
    PulseOpenResult res = PulseAudioSource::create_live();
    if (!PulseAudioSource::is_live_backend_available()) {
      REQUIRE_FALSE(res);
      REQUIRE(res.error.find("libpulse-simple") != std::string::npos);
    } else if (res) {
      REQUIRE(res.source->info().name == kDefaultMonitorDevice);
      res.source->stop();
    } else {
      REQUIRE_FALSE(res.error.empty());
    }
  }
}

} // namespace
} // namespace spectrae
