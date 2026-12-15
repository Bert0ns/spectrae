#include "adapters/audio_pulse/pulse_audio_source.hpp"

#include "core/audio_ring_buffer.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <limits>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#if SPECTRAE_HAVE_PULSE_SIMPLE
#include <pulse/error.h>
#include <pulse/simple.h>
#endif

namespace spectrae::adapters::audio_pulse {
namespace {

constexpr std::uint32_t kDefaultSampleRate = 48000;
constexpr std::uint32_t kDefaultChannels = 2;
constexpr std::uint32_t kMaxChannels = 32;
constexpr std::size_t kDefaultChunkFrames = 512;

PulseAudioConfig normalize_config(PulseAudioConfig config) {
  if (config.device.empty()) {
    config.device = std::string(kDefaultMonitorDevice);
  }
  if (config.app_name.empty()) {
    config.app_name = "Spectrae";
  }
  if (config.stream_name.empty()) {
    config.stream_name = "Audio Monitor";
  }
  if (config.sample_rate == 0U) {
    config.sample_rate = kDefaultSampleRate;
  }
  if (config.channels == 0U) {
    config.channels = kDefaultChannels;
  } else if (config.channels > kMaxChannels) {
    config.channels = kMaxChannels;
  }
  if (config.chunk_frames == 0U) {
    config.chunk_frames = kDefaultChunkFrames;
  }
  if (config.ring_buffer_frames < config.chunk_frames) {
    config.ring_buffer_frames = config.chunk_frames;
  }
  return config;
}

std::string validate_live_config(const PulseAudioConfig& config) {
  if (config.sample_rate == 0U) {
    return "PulseAudioSource: sample_rate must be greater than 0";
  }
  if (config.channels == 0U || config.channels > kMaxChannels) {
    return "PulseAudioSource: channels must be in [1, 32]";
  }
  if (config.chunk_frames == 0U) {
    return "PulseAudioSource: chunk_frames must be greater than 0";
  }
  if (config.ring_buffer_frames == 0U) {
    return "PulseAudioSource: ring_buffer_frames must be greater than 0";
  }
  return {};
}

#if SPECTRAE_HAVE_PULSE_SIMPLE
class LibPulseSimpleStream final : public IPulseStream {
public:
  static std::pair<std::unique_ptr<LibPulseSimpleStream>, std::string>
  open(const PulseAudioConfig& config) {
    pa_sample_spec spec{};
    spec.format = PA_SAMPLE_FLOAT32NE;
    spec.rate = config.sample_rate;
    spec.channels = static_cast<std::uint8_t>(config.channels);

    const std::size_t frag_bytes =
        config.chunk_frames * static_cast<std::size_t>(config.channels) * sizeof(float);
    pa_buffer_attr attr{};
    attr.maxlength = static_cast<std::uint32_t>(-1);
    attr.tlength = static_cast<std::uint32_t>(-1);
    attr.prebuf = static_cast<std::uint32_t>(-1);
    attr.minreq = static_cast<std::uint32_t>(-1);
    attr.fragsize = frag_bytes <= std::numeric_limits<std::uint32_t>::max()
                        ? static_cast<std::uint32_t>(frag_bytes)
                        : static_cast<std::uint32_t>(-1);

    int error = 0;
    pa_simple* handle =
        pa_simple_new(nullptr, config.app_name.c_str(), PA_STREAM_RECORD, config.device.c_str(),
                      config.stream_name.c_str(), &spec, nullptr, &attr, &error);
    if (handle == nullptr) {
      const char* msg = pa_strerror(error);
      return {nullptr, std::string("PulseAudioSource: pa_simple_new failed for '") + config.device +
                           "': " + (msg != nullptr ? msg : "unknown error")};
    }
    return {std::unique_ptr<LibPulseSimpleStream>(new LibPulseSimpleStream(handle)), std::string{}};
  }

  ~LibPulseSimpleStream() override {
    if (handle_ != nullptr) {
      pa_simple_free(handle_);
    }
  }

  std::optional<std::size_t> read(std::span<float> out, std::string& error_message) override {
    if (stop_requested_.load(std::memory_order_acquire) || out.empty()) {
      return 0;
    }
    int error = 0;
    const int rc = pa_simple_read(handle_, out.data(), out.size() * sizeof(float), &error);
    if (rc < 0) {
      if (stop_requested_.load(std::memory_order_acquire)) {
        return 0;
      }
      const char* msg = pa_strerror(error);
      error_message =
          std::string("pa_simple_read failed: ") + (msg != nullptr ? msg : "unknown error");
      return std::nullopt;
    }
    return out.size();
  }

  void request_stop() override {
    stop_requested_.store(true, std::memory_order_release);
  }

  void prepare_start() override {
    stop_requested_.store(false, std::memory_order_release);
  }

private:
  explicit LibPulseSimpleStream(pa_simple* handle) : handle_(handle) {}

  pa_simple* handle_ = nullptr;
  std::atomic<bool> stop_requested_{false};
};
#endif

} // namespace

struct PulseAudioSource::Impl {
  Impl(std::unique_ptr<IPulseStream> in_stream, PulseAudioConfig cfg)
      : info{cfg.device, cfg.sample_rate, cfg.channels}, chunk_frames(cfg.chunk_frames),
        max_backlog_frames(cfg.max_backlog_frames),
        ring(cfg.ring_buffer_frames * static_cast<std::size_t>(cfg.channels)),
        stream(std::move(in_stream)) {}

  void set_error(std::string message) {
    std::lock_guard<std::mutex> lock(error_mutex);
    last_error = std::move(message);
  }

  void clear_error() {
    std::lock_guard<std::mutex> lock(error_mutex);
    last_error.clear();
  }

  void capture_loop() {
    const std::size_t ch = static_cast<std::size_t>(info.channels);
    std::vector<float> scratch(chunk_frames * ch, 0.0F);
    std::string stream_error;

    while (!stop_requested.load(std::memory_order_acquire)) {
      stream_error.clear();
      const std::optional<std::size_t> got = stream->read(scratch, stream_error);
      if (!got) {
        if (!stop_requested.load(std::memory_order_acquire)) {
          set_error(stream_error.empty() ? "PulseAudioSource: stream read error" : stream_error);
        }
        break;
      }
      if (*got == 0U || stop_requested.load(std::memory_order_acquire)) {
        break;
      }

      const std::size_t clamped = std::min(*got, scratch.size());
      const std::size_t aligned = (clamped / ch) * ch;
      if (aligned == 0U) {
        continue;
      }

      std::uint64_t sanitized = 0;
      for (std::size_t i = 0; i < aligned; ++i) {
        if (!std::isfinite(scratch[i])) {
          scratch[i] = 0.0F;
          ++sanitized;
        }
      }
      if (sanitized > 0U) {
        sanitized_samples.fetch_add(sanitized, std::memory_order_relaxed);
      }

      const std::size_t free_slots = ring.available_write();
      const std::size_t writable = std::min(aligned, (free_slots / ch) * ch);
      std::size_t written = 0;
      if (writable > 0U) {
        written = ring.push(std::span<const float>(scratch.data(), writable));
      }
      if (written < aligned) {
        const std::size_t dropped = aligned - written;
        overruns.fetch_add(1U, std::memory_order_relaxed);
        dropped_samples.fetch_add(dropped, std::memory_order_relaxed);
        dropped_frames.fetch_add(dropped / ch, std::memory_order_relaxed);
      }
      if (written > 0U) {
        frames_captured.fetch_add(written / ch, std::memory_order_relaxed);
        samples_captured.fetch_add(written, std::memory_order_release);
      }
    }

    running.store(false, std::memory_order_release);
  }

  const ports::AudioSourceInfo info;
  const std::size_t chunk_frames;
  const std::size_t max_backlog_frames;
  core::AudioRingBuffer ring;
  std::unique_ptr<IPulseStream> stream;

  std::mutex lifecycle_mutex;
  std::thread capture_thread;
  std::atomic<bool> stop_requested{false};
  std::atomic<bool> running{false};

  mutable std::mutex error_mutex;
  std::string last_error;

  std::atomic<std::uint64_t> frames_captured{0};
  std::atomic<std::uint64_t> samples_captured{0};
  std::atomic<std::uint64_t> samples_read{0};
  std::atomic<std::uint64_t> underruns{0};
  std::atomic<std::uint64_t> overruns{0};
  std::atomic<std::uint64_t> dropped_samples{0};
  std::atomic<std::uint64_t> dropped_frames{0};
  std::atomic<std::uint64_t> stale_dropped_frames{0};
  std::atomic<std::uint64_t> sanitized_samples{0};
};

bool PulseAudioSource::is_live_backend_available() noexcept {
  return SPECTRAE_HAVE_PULSE_SIMPLE != 0;
}

PulseOpenResult PulseAudioSource::create_live(PulseAudioConfig config) {
  std::string invalid = validate_live_config(config);
  if (!invalid.empty()) {
    return {nullptr, std::move(invalid)};
  }
  PulseAudioConfig normalized = normalize_config(std::move(config));

#if SPECTRAE_HAVE_PULSE_SIMPLE
  auto [stream, error] = LibPulseSimpleStream::open(normalized);
  if (!stream) {
    return {nullptr, std::move(error)};
  }
  auto source = std::make_unique<PulseAudioSource>(std::move(stream), std::move(normalized), true);
  return {std::move(source), {}};
#else
  (void)normalized;
  return {nullptr,
          "PulseAudioSource: compiled without libpulse-simple support (install libpulse-dev and "
          "rebuild)"};
#endif
}

PulseAudioSource::PulseAudioSource(std::unique_ptr<IPulseStream> stream, PulseAudioConfig config,
                                   bool auto_start)
    : impl_(std::make_unique<Impl>(std::move(stream), normalize_config(std::move(config)))) {
  if (auto_start && impl_->stream != nullptr) {
    start();
  }
}

PulseAudioSource::~PulseAudioSource() {
  if (impl_) {
    stop();
  }
}

bool PulseAudioSource::start() {
  std::lock_guard<std::mutex> lock(impl_->lifecycle_mutex);
  if (impl_->running.load(std::memory_order_acquire)) {
    return true;
  }
  if (impl_->capture_thread.joinable()) {
    impl_->capture_thread.join();
  }
  if (!impl_->stream) {
    impl_->set_error("PulseAudioSource: no stream backend configured");
    return false;
  }
  impl_->clear_error();
  impl_->stop_requested.store(false, std::memory_order_release);
  impl_->stream->prepare_start();
  impl_->running.store(true, std::memory_order_release);
  try {
    impl_->capture_thread = std::thread([this] { impl_->capture_loop(); });
  } catch (...) {
    impl_->running.store(false, std::memory_order_release);
    throw;
  }
  return true;
}

void PulseAudioSource::stop() {
  std::lock_guard<std::mutex> lock(impl_->lifecycle_mutex);
  impl_->stop_requested.store(true, std::memory_order_release);
  if (impl_->stream) {
    impl_->stream->request_stop();
  }
  if (impl_->capture_thread.joinable()) {
    impl_->capture_thread.join();
  }
  impl_->running.store(false, std::memory_order_release);
}

bool PulseAudioSource::is_running() const noexcept {
  return impl_->running.load(std::memory_order_acquire);
}

std::string PulseAudioSource::last_error() const {
  std::lock_guard<std::mutex> lock(impl_->error_mutex);
  return impl_->last_error;
}

PulseAudioStats PulseAudioSource::stats() const noexcept {
  return {
      .frames_captured = impl_->frames_captured.load(std::memory_order_relaxed),
      .samples_captured = impl_->samples_captured.load(std::memory_order_acquire),
      .samples_read = impl_->samples_read.load(std::memory_order_relaxed),
      .underruns = impl_->underruns.load(std::memory_order_relaxed),
      .overruns = impl_->overruns.load(std::memory_order_relaxed),
      .dropped_samples = impl_->dropped_samples.load(std::memory_order_relaxed),
      .dropped_frames = impl_->dropped_frames.load(std::memory_order_relaxed),
      .stale_dropped_frames = impl_->stale_dropped_frames.load(std::memory_order_relaxed),
      .sanitized_samples = impl_->sanitized_samples.load(std::memory_order_relaxed),
  };
}

ports::AudioSourceInfo PulseAudioSource::info() const {
  return impl_->info;
}

std::size_t PulseAudioSource::read(std::span<float> out) {
  const std::size_t ch = static_cast<std::size_t>(impl_->info.channels);
  const std::size_t aligned_requested = (out.size() / ch) * ch;
  if (aligned_requested == 0U) {
    return 0U;
  }

  // Consumer-only backlog bounding: discard oldest whole frames beyond keep_frames to bound
  // audio latency without violating single-producer single-consumer ring ownership.
  if (impl_->max_backlog_frames > 0U) {
    const std::size_t requested_frames = aligned_requested / ch;
    const std::size_t keep_frames = std::max(requested_frames, impl_->max_backlog_frames);
    const std::size_t available_frames = impl_->ring.available_read() / ch;
    if (available_frames > keep_frames) {
      std::size_t frames_to_discard = available_frames - keep_frames;
      std::array<float, 512> discard_buf{};
      const std::size_t chunk_samples = (discard_buf.size() / ch) * ch;
      std::size_t discarded_samples_total = 0;
      while (frames_to_discard > 0U && chunk_samples > 0U) {
        const std::size_t batch_samples = std::min(frames_to_discard * ch, chunk_samples);
        const std::size_t popped_discard =
            impl_->ring.pop(std::span<float>(discard_buf.data(), batch_samples));
        if (popped_discard == 0U) {
          break;
        }
        discarded_samples_total += popped_discard;
        frames_to_discard -= popped_discard / ch;
      }
      if (discarded_samples_total > 0U) {
        const std::uint64_t discarded_frames = discarded_samples_total / ch;
        impl_->stale_dropped_frames.fetch_add(discarded_frames, std::memory_order_relaxed);
        impl_->dropped_frames.fetch_add(discarded_frames, std::memory_order_relaxed);
        impl_->dropped_samples.fetch_add(discarded_samples_total, std::memory_order_relaxed);
      }
    }
  }

  const std::size_t popped = impl_->ring.pop(out.first(aligned_requested));
  if (popped > 0U) {
    impl_->samples_read.fetch_add(popped, std::memory_order_relaxed);
  }
  if (popped < aligned_requested) {
    impl_->underruns.fetch_add(1U, std::memory_order_relaxed);
  }
  return popped;
}

} // namespace spectrae::adapters::audio_pulse
