#include "adapters/audio_wasapi/wasapi_audio_source.hpp"

#include "core/audio_ring_buffer.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <utility>

#if SPECTRAE_HAVE_WASAPI_MINIAUDIO
#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MINIAUDIO_IMPLEMENTATION
#include <miniaudio.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif
#endif

namespace spectrae::adapters::audio_wasapi {
namespace {

constexpr std::uint32_t kDefaultSampleRate = 48000;
constexpr std::uint32_t kDefaultChannels = 2;
constexpr std::uint32_t kMaxChannels = 32;
constexpr std::size_t kDefaultRingBufferFrames = 8192;

WasapiAudioConfig normalize_config(WasapiAudioConfig config) {
  if (config.device.empty()) {
    config.device = std::string(kDefaultLoopbackDevice);
  }
  if (config.sample_rate == 0U) {
    config.sample_rate = kDefaultSampleRate;
  }
  if (config.channels == 0U) {
    config.channels = kDefaultChannels;
  } else if (config.channels > kMaxChannels) {
    config.channels = kMaxChannels;
  }
  if (config.ring_buffer_frames == 0U) {
    config.ring_buffer_frames = kDefaultRingBufferFrames;
  }
  return config;
}

std::string validate_live_config(const WasapiAudioConfig& config) {
  if (config.sample_rate == 0U) {
    return "WasapiAudioSource: sample_rate must be greater than 0";
  }
  if (config.channels == 0U || config.channels > kMaxChannels) {
    return "WasapiAudioSource: channels must be in [1, 32]";
  }
  if (config.ring_buffer_frames == 0U) {
    return "WasapiAudioSource: ring_buffer_frames must be greater than 0";
  }
  return {};
}

#if SPECTRAE_HAVE_WASAPI_MINIAUDIO
class MiniaudioWasapiBackend final : public IWasapiBackend {
public:
  static std::pair<std::unique_ptr<MiniaudioWasapiBackend>, std::string>
  open(const WasapiAudioConfig& config) {
    auto backend = std::unique_ptr<MiniaudioWasapiBackend>(new MiniaudioWasapiBackend());

    const ma_backend backends[] = {ma_backend_wasapi};
    const ma_result ctx_rc = ma_context_init(backends, 1U, nullptr, &backend->context_);
    if (ctx_rc != MA_SUCCESS) {
      const char* desc = ma_result_description(ctx_rc);
      return {nullptr, std::string("WasapiAudioSource: ma_context_init failed: ") +
                           (desc != nullptr ? desc : "unknown error")};
    }
    backend->context_initialized_ = true;

    ma_device_id selected_id{};
    bool has_selected_id = false;
    if (!config.device.empty() && config.device != kDefaultLoopbackDevice) {
      ma_device_info* playback_infos = nullptr;
      ma_uint32 playback_count = 0;
      const ma_result enum_rc = ma_context_get_devices(&backend->context_, &playback_infos,
                                                       &playback_count, nullptr, nullptr);
      if (enum_rc != MA_SUCCESS) {
        const char* desc = ma_result_description(enum_rc);
        return {nullptr, std::string("WasapiAudioSource: ma_context_get_devices failed: ") +
                             (desc != nullptr ? desc : "unknown error")};
      }
      for (ma_uint32 i = 0; i < playback_count; ++i) {
        if (config.device == playback_infos[i].name) {
          selected_id = playback_infos[i].id;
          has_selected_id = true;
          break;
        }
      }
      if (!has_selected_id) {
        return {nullptr, std::string("WasapiAudioSource: playback device '") + config.device +
                             "' not found"};
      }
    }

    ma_device_config dev_cfg = ma_device_config_init(ma_device_type_loopback);
    dev_cfg.sampleRate = config.sample_rate;
    dev_cfg.capture.pDeviceID = has_selected_id ? &selected_id : nullptr;
    dev_cfg.capture.format = ma_format_f32;
    dev_cfg.capture.channels = config.channels;
    dev_cfg.capture.shareMode = ma_share_mode_shared;
    dev_cfg.dataCallback = &MiniaudioWasapiBackend::on_data;
    dev_cfg.notificationCallback = &MiniaudioWasapiBackend::on_notification;
    dev_cfg.pUserData = backend.get();

    const ma_result dev_rc = ma_device_init(&backend->context_, &dev_cfg, &backend->device_);
    if (dev_rc != MA_SUCCESS) {
      const char* desc = ma_result_description(dev_rc);
      return {nullptr, std::string("WasapiAudioSource: ma_device_init failed for '") +
                           config.device + "': " + (desc != nullptr ? desc : "unknown error")};
    }
    backend->device_initialized_ = true;

    return {std::move(backend), std::string{}};
  }

  ~MiniaudioWasapiBackend() override {
    stop();
    if (device_initialized_) {
      ma_device_uninit(&device_);
      device_initialized_ = false;
    }
    if (context_initialized_) {
      (void)ma_context_uninit(&context_);
      context_initialized_ = false;
    }
  }

  bool start(WasapiCallbacks callbacks, std::string& error_message) override {
    if (!device_initialized_) {
      error_message = "WasapiAudioSource: device not initialized";
      return false;
    }
    callbacks_ = std::move(callbacks);
    stop_requested_.store(false, std::memory_order_release);
    const ma_result rc = ma_device_start(&device_);
    if (rc != MA_SUCCESS) {
      stop_requested_.store(true, std::memory_order_release);
      const char* desc = ma_result_description(rc);
      error_message = std::string("WasapiAudioSource: ma_device_start failed: ") +
                      (desc != nullptr ? desc : "unknown error");
      return false;
    }
    return true;
  }

  void stop() override {
    stop_requested_.store(true, std::memory_order_release);
    if (device_initialized_) {
      (void)ma_device_stop(&device_);
    }
  }

  bool is_started() const noexcept override {
    return device_initialized_ && ma_device_get_state(&device_) == ma_device_state_started;
  }

private:
  MiniaudioWasapiBackend() = default;

  static void on_data(ma_device* device, void* /*output*/, const void* input,
                      ma_uint32 frame_count) {
    if (device == nullptr || input == nullptr || frame_count == 0U) {
      return;
    }
    auto* self = static_cast<MiniaudioWasapiBackend*>(device->pUserData);
    if (self == nullptr || self->stop_requested_.load(std::memory_order_acquire)) {
      return;
    }
    const std::size_t ch = static_cast<std::size_t>(device->capture.channels);
    const std::size_t sample_count = static_cast<std::size_t>(frame_count) * ch;
    if (sample_count == 0U || !self->callbacks_.on_samples) {
      return;
    }
    self->callbacks_.on_samples(
        std::span<const float>(static_cast<const float*>(input), sample_count));
  }

  static void on_notification(const ma_device_notification* notification) {
    if (notification == nullptr || notification->pDevice == nullptr) {
      return;
    }
    auto* self = static_cast<MiniaudioWasapiBackend*>(notification->pDevice->pUserData);
    if (self == nullptr || self->stop_requested_.load(std::memory_order_acquire)) {
      return;
    }
    if (notification->type == ma_device_notification_type_stopped && self->callbacks_.on_error) {
      self->callbacks_.on_error("WasapiAudioSource: WASAPI loopback device stopped unexpectedly");
    } else if ((notification->type == ma_device_notification_type_started ||
                notification->type == ma_device_notification_type_rerouted) &&
               self->callbacks_.on_resumed) {
      self->callbacks_.on_resumed();
    }
  }

  ma_context context_{};
  bool context_initialized_ = false;
  ma_device device_{};
  bool device_initialized_ = false;
  std::atomic<bool> stop_requested_{false};
  WasapiCallbacks callbacks_;
};
#endif

} // namespace

struct WasapiAudioSource::Impl {
  Impl(std::unique_ptr<IWasapiBackend> in_backend, WasapiAudioConfig cfg)
      : info{cfg.device, cfg.sample_rate, cfg.channels}, max_backlog_frames(cfg.max_backlog_frames),
        ring(cfg.ring_buffer_frames * static_cast<std::size_t>(cfg.channels)),
        backend(std::move(in_backend)) {}

  void set_error(std::string message) {
    std::lock_guard<std::mutex> lock(error_mutex);
    last_error = std::move(message);
  }

  void clear_error() {
    std::lock_guard<std::mutex> lock(error_mutex);
    last_error.clear();
  }

  std::string copy_error() const {
    std::lock_guard<std::mutex> lock(error_mutex);
    return last_error;
  }

  void handle_samples(std::span<const float> samples) {
    if (stop_requested.load(std::memory_order_acquire) || samples.empty()) {
      return;
    }

    const std::size_t ch = static_cast<std::size_t>(info.channels);
    const std::size_t aligned = (samples.size() / ch) * ch;
    if (aligned == 0U) {
      return;
    }

    const std::size_t free_slots = ring.available_write();
    const std::size_t writable = std::min(aligned, (free_slots / ch) * ch);

    std::array<float, 1024> scratch{};
    const std::size_t max_chunk = (scratch.size() / ch) * ch;
    std::size_t written_total = 0;
    std::uint64_t sanitized = 0;

    std::size_t offset = 0;
    while (offset < writable && max_chunk > 0U) {
      const std::size_t n = std::min(max_chunk, writable - offset);
      for (std::size_t i = 0; i < n; ++i) {
        const float sample = samples[offset + i];
        if (std::isfinite(sample)) {
          scratch[i] = sample;
        } else {
          scratch[i] = 0.0F;
          ++sanitized;
        }
      }
      const std::size_t pushed = ring.push(std::span<const float>(scratch.data(), n));
      written_total += pushed;
      if (pushed < n) {
        break;
      }
      offset += n;
    }

    for (std::size_t i = writable; i < aligned; ++i) {
      if (!std::isfinite(samples[i])) {
        ++sanitized;
      }
    }

    if (sanitized > 0U) {
      sanitized_samples.fetch_add(sanitized, std::memory_order_relaxed);
    }
    if (written_total < aligned) {
      const std::size_t dropped = aligned - written_total;
      overruns.fetch_add(1U, std::memory_order_relaxed);
      dropped_samples.fetch_add(dropped, std::memory_order_relaxed);
      dropped_frames.fetch_add(dropped / ch, std::memory_order_relaxed);
    }
    if (written_total > 0U) {
      frames_captured.fetch_add(written_total / ch, std::memory_order_relaxed);
      samples_captured.fetch_add(written_total, std::memory_order_release);
    }
  }

  void handle_error(std::string_view message) {
    if (!stop_requested.load(std::memory_order_acquire)) {
      set_error(message.empty() ? std::string("WasapiAudioSource: capture backend error")
                                : std::string(message));
    }
    running.store(false, std::memory_order_release);
  }

  void handle_resumed() {
    if (stop_requested.load(std::memory_order_acquire)) {
      return;
    }
    clear_error();
    running.store(true, std::memory_order_release);
  }

  const ports::AudioSourceInfo info;
  const std::size_t max_backlog_frames;
  core::AudioRingBuffer ring;

  std::mutex lifecycle_mutex;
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

  // Declared last so ~Impl() tears down the backend before mutexes, atomics, and ring buffer.
  std::unique_ptr<IWasapiBackend> backend;
};

bool WasapiAudioSource::is_live_backend_available() noexcept {
  return SPECTRAE_HAVE_WASAPI_MINIAUDIO != 0;
}

WasapiOpenResult WasapiAudioSource::create_live(WasapiAudioConfig config) {
  std::string invalid = validate_live_config(config);
  if (!invalid.empty()) {
    return {nullptr, std::move(invalid)};
  }
  WasapiAudioConfig normalized = normalize_config(std::move(config));

#if SPECTRAE_HAVE_WASAPI_MINIAUDIO
  auto [backend, error] = MiniaudioWasapiBackend::open(normalized);
  if (!backend) {
    return {nullptr, std::move(error)};
  }
  auto source =
      std::make_unique<WasapiAudioSource>(std::move(backend), std::move(normalized), false);
  if (!source->start()) {
    std::string start_err = source->last_error();
    return {nullptr, start_err.empty() ? "WasapiAudioSource: failed to start live capture"
                                       : std::move(start_err)};
  }
  return {std::move(source), {}};
#else
  (void)normalized;
  return {nullptr, "WasapiAudioSource: live WASAPI loopback capture is only available on Windows "
                   "(SPECTRAE_HAVE_WASAPI_MINIAUDIO=0)"};
#endif
}

WasapiAudioSource::WasapiAudioSource(std::unique_ptr<IWasapiBackend> backend,
                                     WasapiAudioConfig config, bool auto_start)
    : impl_(std::make_unique<Impl>(std::move(backend), normalize_config(std::move(config)))) {
  if (auto_start && impl_->backend != nullptr) {
    start();
  }
}

WasapiAudioSource::~WasapiAudioSource() {
  if (impl_) {
    stop();
    impl_->backend.reset();
  }
}

bool WasapiAudioSource::start() {
  std::lock_guard<std::mutex> lock(impl_->lifecycle_mutex);
  if (impl_->running.load(std::memory_order_acquire) && impl_->backend &&
      impl_->backend->is_started()) {
    return true;
  }
  if (!impl_->backend) {
    impl_->set_error("WasapiAudioSource: no backend configured");
    return false;
  }

  impl_->backend->stop();
  impl_->clear_error();
  impl_->stop_requested.store(false, std::memory_order_release);
  impl_->running.store(true, std::memory_order_release);

  WasapiCallbacks callbacks{
      .on_samples = [impl_ptr = impl_.get()](
                        std::span<const float> samples) { impl_ptr->handle_samples(samples); },
      .on_error = [impl_ptr =
                       impl_.get()](std::string_view message) { impl_ptr->handle_error(message); },
      .on_resumed = [impl_ptr = impl_.get()]() { impl_ptr->handle_resumed(); },
  };
  std::string start_error;
  if (!impl_->backend->start(std::move(callbacks), start_error)) {
    impl_->running.store(false, std::memory_order_release);
    if (impl_->copy_error().empty()) {
      impl_->set_error(start_error.empty() ? "WasapiAudioSource: failed to start backend"
                                           : std::move(start_error));
    }
    return false;
  }
  return true;
}

void WasapiAudioSource::stop() {
  std::lock_guard<std::mutex> lock(impl_->lifecycle_mutex);
  impl_->stop_requested.store(true, std::memory_order_release);
  if (impl_->backend) {
    impl_->backend->stop();
  }
  impl_->running.store(false, std::memory_order_release);
}

bool WasapiAudioSource::is_running() const noexcept {
  return impl_->running.load(std::memory_order_acquire) && impl_->backend &&
         impl_->backend->is_started();
}

std::string WasapiAudioSource::last_error() const {
  return impl_->copy_error();
}

WasapiAudioStats WasapiAudioSource::stats() const noexcept {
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

ports::AudioSourceInfo WasapiAudioSource::info() const {
  return impl_->info;
}

std::size_t WasapiAudioSource::read(std::span<float> out) {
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

} // namespace spectrae::adapters::audio_wasapi
