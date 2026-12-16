#include "adapters/audio_wasapi/wasapi_audio_source.hpp"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <limits>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace spectrae {
namespace {

using adapters::audio_wasapi::IWasapiBackend;
using adapters::audio_wasapi::kDefaultLoopbackDevice;
using adapters::audio_wasapi::WasapiAudioConfig;
using adapters::audio_wasapi::WasapiAudioSource;
using adapters::audio_wasapi::WasapiAudioStats;
using adapters::audio_wasapi::WasapiCallbacks;
using adapters::audio_wasapi::WasapiOpenResult;

class FakeWasapiBackend final : public IWasapiBackend {
public:
  void set_fail_next_start(std::string message) {
    std::lock_guard<std::mutex> lock(mutex_);
    next_start_error_ = std::move(message);
  }

  bool start(WasapiCallbacks callbacks, std::string& error_message) override {
    std::lock_guard<std::mutex> lock(mutex_);
    ++start_calls_;
    if (!next_start_error_.empty()) {
      error_message = std::move(next_start_error_);
      next_start_error_.clear();
      started_.store(false, std::memory_order_release);
      callbacks_ = {};
      return false;
    }
    callbacks_ = std::move(callbacks);
    started_.store(true, std::memory_order_release);
    return true;
  }

  void stop() override {
    std::lock_guard<std::mutex> lock(mutex_);
    ++stop_calls_;
    started_.store(false, std::memory_order_release);
    callbacks_ = {};
  }

  bool is_started() const noexcept override {
    return started_.load(std::memory_order_acquire);
  }

  void emit_samples(std::span<const float> samples) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!started_.load(std::memory_order_acquire) || !callbacks_.on_samples) {
      return;
    }
    callbacks_.on_samples(samples);
  }

  void emit_error(std::string_view message) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!started_.load(std::memory_order_acquire) || !callbacks_.on_error) {
      return;
    }
    started_.store(false, std::memory_order_release);
    callbacks_.on_error(message);
  }

  void emit_resumed() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!callbacks_.on_resumed) {
      return;
    }
    started_.store(true, std::memory_order_release);
    callbacks_.on_resumed();
  }

  void set_started(bool started) {
    std::lock_guard<std::mutex> lock(mutex_);
    started_.store(started, std::memory_order_release);
  }

  [[nodiscard]] std::size_t start_calls() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return start_calls_;
  }

  [[nodiscard]] std::size_t stop_calls() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return stop_calls_;
  }

private:
  mutable std::mutex mutex_;
  WasapiCallbacks callbacks_;
  std::string next_start_error_;
  std::atomic<bool> started_{false};
  std::size_t start_calls_ = 0;
  std::size_t stop_calls_ = 0;
};

std::string read_env_var(const char* name) {
#ifdef _MSC_VER
  char* raw = nullptr;
  std::size_t len = 0;
  if (_dupenv_s(&raw, &len, name) != 0 || raw == nullptr) {
    return {};
  }
  std::string value(raw);
  std::free(raw);
  return value;
#else
  const char* raw = std::getenv(name);
  return raw != nullptr ? std::string(raw) : std::string{};
#endif
}

TEST_CASE("WasapiAudioSource defaults to loopback sentinel and normalizes config",
          "[audio][wasapi]") {
  {
    auto backend = std::make_unique<FakeWasapiBackend>();
    WasapiAudioSource source(std::move(backend));
    const ports::AudioSourceInfo info = source.info();
    REQUIRE(info.name == kDefaultLoopbackDevice);
    REQUIRE(info.sample_rate == 48000U);
    REQUIRE(info.channels == 2U);
  }

  {
    auto backend = std::make_unique<FakeWasapiBackend>();
    WasapiAudioConfig cfg;
    cfg.device.clear();
    cfg.sample_rate = 0U;
    cfg.channels = 99U;
    cfg.ring_buffer_frames = 0U;
    WasapiAudioSource source(std::move(backend), cfg, false);
    const ports::AudioSourceInfo info = source.info();
    REQUIRE(info.name == kDefaultLoopbackDevice);
    REQUIRE(info.sample_rate == 48000U);
    REQUIRE(info.channels == 32U);
  }

  {
    auto backend = std::make_unique<FakeWasapiBackend>();
    WasapiAudioConfig cfg;
    cfg.device = "Speakers (Realtek(R) Audio)";
    cfg.sample_rate = 44100U;
    cfg.channels = 1U;
    WasapiAudioSource source(std::move(backend), cfg, false);
    const ports::AudioSourceInfo info = source.info();
    REQUIRE(info.name == cfg.device);
    REQUIRE(info.sample_rate == 44100U);
    REQUIRE(info.channels == 1U);
  }
}

TEST_CASE("WasapiAudioSource callback pushes frames into SPSC ring buffer and read() never blocks",
          "[audio][wasapi]") {
  auto owned_backend = std::make_unique<FakeWasapiBackend>();
  FakeWasapiBackend* fake = owned_backend.get();

  WasapiAudioConfig cfg;
  cfg.sample_rate = 48000U;
  cfg.channels = 2U;
  cfg.ring_buffer_frames = 64U;

  WasapiAudioSource source(std::move(owned_backend), cfg);
  REQUIRE(source.is_running());

  // Empty ring buffer: read() returns 0 immediately and counts an underrun.
  std::vector<float> out(8U, -1.0F);
  REQUIRE(source.read(out) == 0U);
  REQUIRE(source.stats().underruns == 1U);

  // Empty and sub-frame spans return 0 without incrementing underruns.
  REQUIRE(source.read(std::span<float>{}) == 0U);
  std::vector<float> sub_frame(1U, 0.0F);
  REQUIRE(source.read(sub_frame) == 0U);
  REQUIRE(source.stats().underruns == 1U);

  // Feed 4 stereo frames plus a trailing unaligned sample (ignored to keep whole frames).
  const std::vector<float> input{0.1F, -0.1F, 0.2F, -0.2F, 0.3F, -0.3F, 0.4F, -0.4F, 0.99F};
  fake->emit_samples(input);
  REQUIRE(source.stats().frames_captured == 4U);
  REQUIRE(source.stats().samples_captured == 8U);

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
}

TEST_CASE("WasapiAudioSource counts ring-buffer overruns and preserves oldest whole frames",
          "[audio][wasapi]") {
  auto owned_backend = std::make_unique<FakeWasapiBackend>();
  FakeWasapiBackend* fake = owned_backend.get();

  WasapiAudioConfig cfg;
  cfg.channels = 2U;
  cfg.ring_buffer_frames = 8U; // 16 samples capacity

  WasapiAudioSource source(std::move(owned_backend), cfg);

  // Push 4 chunks of 4 stereo frames = 32 samples into a 16-sample ring buffer before reading.
  for (int c = 0; c < 4; ++c) {
    std::vector<float> chunk(8U);
    for (std::size_t i = 0; i < chunk.size(); ++i) {
      chunk[i] = static_cast<float>(c * 8 + static_cast<int>(i));
    }
    fake->emit_samples(chunk);
  }

  const WasapiAudioStats st = source.stats();
  REQUIRE(st.samples_captured == 16U);
  REQUIRE(st.overruns == 2U);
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

TEST_CASE("WasapiAudioSource bounds backlog latency and discards oldest stale frames",
          "[audio][wasapi]") {
  {
    auto owned_backend = std::make_unique<FakeWasapiBackend>();
    FakeWasapiBackend* fake = owned_backend.get();

    WasapiAudioConfig cfg;
    cfg.channels = 2U;
    cfg.ring_buffer_frames = 128U;
    cfg.max_backlog_frames = 16U;

    WasapiAudioSource source(std::move(owned_backend), cfg);

    std::vector<float> samples(64U * 2U);
    for (std::size_t i = 0; i < samples.size(); ++i) {
      samples[i] = static_cast<float>(i);
    }
    fake->emit_samples(samples);

    // Requesting 8 frames keeps max(8, 16) = 16 frames, discarding the oldest 48 frames.
    std::vector<float> first(16U, -1.0F);
    REQUIRE(source.read(first) == 16U);
    for (std::size_t i = 0; i < first.size(); ++i) {
      REQUIRE(first[i] == static_cast<float>(96U + i));
    }

    const WasapiAudioStats st = source.stats();
    REQUIRE(st.stale_dropped_frames == 48U);
    REQUIRE(st.dropped_frames == 48U);
    REQUIRE(st.dropped_samples == 96U);
    REQUIRE(st.overruns == 0U);
    REQUIRE(st.underruns == 0U);

    // Remaining 8 buffered frames are read cleanly without further discards.
    std::vector<float> second(16U, -1.0F);
    REQUIRE(source.read(second) == 16U);
    for (std::size_t i = 0; i < second.size(); ++i) {
      REQUIRE(second[i] == static_cast<float>(112U + i));
    }
    REQUIRE(source.stats().stale_dropped_frames == 48U);
  }

  {
    // When requested_frames exceeds max_backlog_frames, keep_frames honors requested_frames.
    auto owned_backend = std::make_unique<FakeWasapiBackend>();
    FakeWasapiBackend* fake = owned_backend.get();

    WasapiAudioConfig cfg;
    cfg.channels = 2U;
    cfg.ring_buffer_frames = 64U;
    cfg.max_backlog_frames = 4U;

    WasapiAudioSource source(std::move(owned_backend), cfg);

    std::vector<float> samples(32U * 2U);
    for (std::size_t i = 0; i < samples.size(); ++i) {
      samples[i] = static_cast<float>(i);
    }
    fake->emit_samples(samples);

    std::vector<float> out(24U, -1.0F); // 12 frames > max_backlog_frames (4)
    REQUIRE(source.read(out) == 24U);
    for (std::size_t i = 0; i < out.size(); ++i) {
      REQUIRE(out[i] == static_cast<float>(40U + i));
    }
    const WasapiAudioStats st = source.stats();
    REQUIRE(st.stale_dropped_frames == 20U);
    REQUIRE(st.dropped_frames == 20U);
    REQUIRE(st.underruns == 0U);
  }
}

TEST_CASE("WasapiAudioSource max_backlog_frames = 0 preserves lossless FIFO reads",
          "[audio][wasapi]") {
  auto owned_backend = std::make_unique<FakeWasapiBackend>();
  FakeWasapiBackend* fake = owned_backend.get();

  WasapiAudioConfig cfg;
  cfg.channels = 2U;
  cfg.ring_buffer_frames = 128U;
  cfg.max_backlog_frames = 0U;

  WasapiAudioSource source(std::move(owned_backend), cfg);

  std::vector<float> samples(64U * 2U);
  for (std::size_t i = 0; i < samples.size(); ++i) {
    samples[i] = static_cast<float>(i);
  }
  fake->emit_samples(samples);

  for (std::size_t chunk = 0; chunk < 8U; ++chunk) {
    std::vector<float> out(16U, -1.0F);
    REQUIRE(source.read(out) == 16U);
    for (std::size_t i = 0; i < out.size(); ++i) {
      REQUIRE(out[i] == static_cast<float>(chunk * 16U + i));
    }
  }

  const WasapiAudioStats st = source.stats();
  REQUIRE(st.stale_dropped_frames == 0U);
  REQUIRE(st.dropped_frames == 0U);
  REQUIRE(st.dropped_samples == 0U);
}

TEST_CASE("WasapiAudioSource sanitizes non-finite PCM samples across large callbacks",
          "[audio][wasapi]") {
  auto owned_backend = std::make_unique<FakeWasapiBackend>();
  FakeWasapiBackend* fake = owned_backend.get();

  WasapiAudioConfig cfg;
  cfg.channels = 2U;
  cfg.ring_buffer_frames = 2048U;
  cfg.max_backlog_frames = 0U;

  WasapiAudioSource source(std::move(owned_backend), cfg);

  const float nan_val = std::numeric_limits<float>::quiet_NaN();
  const float inf_val = std::numeric_limits<float>::infinity();

  // Exercise multi-chunk sanitization (> 1024 floats in one callback).
  std::vector<float> large(1500U, 0.25F);
  large[1] = nan_val;
  large[2] = inf_val;
  large[4] = -inf_val;
  large[1200] = nan_val;
  large[1499] = inf_val;
  fake->emit_samples(large);

  std::vector<float> out(1500U, -99.0F);
  REQUIRE(source.read(out) == 1500U);
  for (float sample : out) {
    REQUIRE(std::isfinite(sample));
  }
  REQUIRE(out[0] == 0.25F);
  REQUIRE(out[1] == 0.0F);
  REQUIRE(out[2] == 0.0F);
  REQUIRE(out[4] == 0.0F);
  REQUIRE(out[1200] == 0.0F);
  REQUIRE(out[1499] == 0.0F);
  REQUIRE(source.stats().sanitized_samples == 5U);
}

TEST_CASE("WasapiAudioSource supports concurrent SPSC callback producer and consumer reads",
          "[audio][wasapi]") {
  auto owned_backend = std::make_unique<FakeWasapiBackend>();
  FakeWasapiBackend* fake = owned_backend.get();

  WasapiAudioConfig cfg;
  cfg.channels = 2U;
  cfg.ring_buffer_frames = 256U;
  cfg.max_backlog_frames = 0U;

  WasapiAudioSource source(std::move(owned_backend), cfg);

  constexpr std::size_t kTotalFrames = 2048U;
  std::thread producer([fake] {
    for (std::size_t base = 0; base < kTotalFrames; base += 16U) {
      std::vector<float> block(32U);
      for (std::size_t i = 0; i < block.size(); ++i) {
        block[i] = static_cast<float>(base * 2U + i);
      }
      fake->emit_samples(block);
    }
  });

  std::vector<float> consumed;
  consumed.reserve(kTotalFrames * 2U);
  std::vector<float> scratch(64U, 0.0F);
  while (source.stats().samples_captured < kTotalFrames * 2U ||
         consumed.size() < source.stats().samples_captured) {
    const std::size_t got = source.read(scratch);
    if (got > 0U) {
      consumed.insert(consumed.end(), scratch.begin(),
                      scratch.begin() + static_cast<std::ptrdiff_t>(got));
    } else {
      std::this_thread::yield();
    }
    if (source.stats().dropped_samples > 0U) {
      break;
    }
  }
  producer.join();

  // Drain any remaining samples after producer joins.
  while (true) {
    const std::size_t got = source.read(scratch);
    if (got == 0U) {
      break;
    }
    consumed.insert(consumed.end(), scratch.begin(),
                    scratch.begin() + static_cast<std::ptrdiff_t>(got));
  }

  REQUIRE(consumed.size() + source.stats().dropped_samples == kTotalFrames * 2U);
  REQUIRE(consumed.size() % 2U == 0U);
}

TEST_CASE("WasapiAudioSource supports clean stop, idempotent calls, and restart",
          "[audio][wasapi]") {
  auto owned_backend = std::make_unique<FakeWasapiBackend>();
  FakeWasapiBackend* fake = owned_backend.get();

  WasapiAudioConfig cfg;
  cfg.channels = 2U;

  WasapiAudioSource source(std::move(owned_backend), cfg, /*auto_start=*/false);
  REQUIRE_FALSE(source.is_running());

  REQUIRE(source.start());
  REQUIRE(source.start()); // Idempotent.
  REQUIRE(source.is_running());
  REQUIRE(fake->start_calls() == 1U);

  fake->emit_samples(std::vector<float>{0.1F, 0.2F, 0.3F, 0.4F});

  source.stop();
  source.stop(); // Idempotent.
  REQUIRE_FALSE(source.is_running());
  REQUIRE(fake->stop_calls() >= 1U);

  // Samples emitted after stop must be ignored.
  fake->emit_samples(std::vector<float>{9.0F, 9.0F});

  std::vector<float> first(4U, 0.0F);
  REQUIRE(source.read(first) == 4U);
  REQUIRE(first == std::vector<float>{0.1F, 0.2F, 0.3F, 0.4F});

  // Restart on the same backend and verify capture resumes cleanly.
  REQUIRE(source.start());
  REQUIRE(source.is_running());
  fake->emit_samples(std::vector<float>{0.5F, 0.6F, 0.7F, 0.8F});
  source.stop();

  std::vector<float> second(4U, 0.0F);
  REQUIRE(source.read(second) == 4U);
  REQUIRE(second == std::vector<float>{0.5F, 0.6F, 0.7F, 0.8F});
}

TEST_CASE("WasapiAudioSource propagates backend errors and handles null backend",
          "[audio][wasapi]") {
  {
    WasapiAudioSource empty(nullptr);
    REQUIRE_FALSE(empty.is_running());
    REQUIRE_FALSE(empty.start());
    REQUIRE_FALSE(empty.last_error().empty());
    std::vector<float> out(4U, 0.0F);
    REQUIRE(empty.read(out) == 0U);
  }

  {
    auto owned_backend = std::make_unique<FakeWasapiBackend>();
    FakeWasapiBackend* fake = owned_backend.get();
    fake->set_fail_next_start("endpoint unavailable");

    WasapiAudioSource source(std::move(owned_backend));
    REQUIRE_FALSE(source.is_running());
    REQUIRE(source.last_error() == "endpoint unavailable");
  }

  {
    auto owned_backend = std::make_unique<FakeWasapiBackend>();
    FakeWasapiBackend* fake = owned_backend.get();
    WasapiAudioSource source(std::move(owned_backend));
    REQUIRE(source.is_running());

    fake->emit_error("loopback device invalidated");
    REQUIRE_FALSE(source.is_running());
    REQUIRE(source.last_error() == "loopback device invalidated");

    // Can restart cleanly after an unexpected backend error.
    REQUIRE(source.start());
    REQUIRE(source.is_running());
    REQUIRE(source.last_error().empty());
  }
}

TEST_CASE("WasapiAudioSource restores running state on reroute resume and detects silent stops",
          "[audio][wasapi]") {
  {
    auto owned_backend = std::make_unique<FakeWasapiBackend>();
    FakeWasapiBackend* fake = owned_backend.get();
    WasapiAudioSource source(std::move(owned_backend));
    REQUIRE(source.is_running());

    fake->emit_error("WasapiAudioSource: WASAPI loopback device stopped unexpectedly");
    REQUIRE_FALSE(source.is_running());
    REQUIRE(source.last_error() ==
            "WasapiAudioSource: WASAPI loopback device stopped unexpectedly");

    fake->emit_resumed();
    REQUIRE(source.is_running());
    REQUIRE(source.last_error().empty());

    const std::vector<float> resumed_samples{0.25F, -0.25F, 0.5F, -0.5F};
    fake->emit_samples(resumed_samples);
    std::vector<float> out(4U, 0.0F);
    REQUIRE(source.read(out) == 4U);
    REQUIRE(out == resumed_samples);
  }

  {
    auto owned_backend = std::make_unique<FakeWasapiBackend>();
    FakeWasapiBackend* fake = owned_backend.get();
    WasapiAudioSource source(std::move(owned_backend));
    REQUIRE(source.is_running());
    REQUIRE(fake->start_calls() == 1U);

    // Backend stops silently (e.g. device unplugged without notification): is_running() reflects
    // backend state and start() re-attempts starting.
    fake->set_started(false);
    REQUIRE_FALSE(source.is_running());

    REQUIRE(source.start());
    REQUIRE(source.is_running());
    REQUIRE(fake->start_calls() == 2U);
  }
}

TEST_CASE("WasapiAudioSource::create_live validates config and handles platform availability",
          "[audio][wasapi]") {
  WasapiAudioConfig bad_rate;
  bad_rate.sample_rate = 0U;
  WasapiOpenResult bad_rate_res = WasapiAudioSource::create_live(bad_rate);
  REQUIRE_FALSE(bad_rate_res);
  REQUIRE_FALSE(bad_rate_res.error.empty());

  WasapiAudioConfig bad_channels;
  bad_channels.channels = 0U;
  WasapiOpenResult bad_ch_res = WasapiAudioSource::create_live(bad_channels);
  REQUIRE_FALSE(bad_ch_res);
  REQUIRE_FALSE(bad_ch_res.error.empty());

  WasapiAudioConfig bad_ring;
  bad_ring.ring_buffer_frames = 0U;
  WasapiOpenResult bad_ring_res = WasapiAudioSource::create_live(bad_ring);
  REQUIRE_FALSE(bad_ring_res);
  REQUIRE_FALSE(bad_ring_res.error.empty());

  WasapiAudioConfig bad_device;
  bad_device.device = "spectrae_nonexistent_wasapi_device_xyz";
  WasapiOpenResult bad_dev_res = WasapiAudioSource::create_live(bad_device);
  REQUIRE_FALSE(bad_dev_res);
  REQUIRE_FALSE(bad_dev_res.error.empty());

#if defined(_WIN32)
  REQUIRE(WasapiAudioSource::is_live_backend_available());
#else
  REQUIRE_FALSE(WasapiAudioSource::is_live_backend_available());
  REQUIRE(bad_dev_res.error.find("SPECTRAE_HAVE_WASAPI_MINIAUDIO=0") != std::string::npos);

  WasapiOpenResult default_res = WasapiAudioSource::create_live();
  REQUIRE_FALSE(default_res);
  REQUIRE(default_res.error.find("Windows") != std::string::npos);
#endif

  if (read_env_var("SPECTRAE_RUN_LIVE_WASAPI_TEST") == "1") {
    WasapiOpenResult res = WasapiAudioSource::create_live();
    if (!WasapiAudioSource::is_live_backend_available()) {
      REQUIRE_FALSE(res);
    } else if (res) {
      REQUIRE(res.source->info().name == kDefaultLoopbackDevice);
      res.source->stop();
    } else {
      REQUIRE_FALSE(res.error.empty());
    }
  }
}

} // namespace
} // namespace spectrae
