#include "adapters/audio_android/android_audio_source.hpp"

#include "core/audio_ring_buffer.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <mutex>
#include <utility>

namespace spectrae::adapters::audio_android {
namespace {

constexpr std::uint32_t kDefaultSampleRate = 48000;
constexpr std::uint32_t kDefaultChannels = 2;
constexpr std::uint32_t kMaxChannels = 32;
constexpr std::size_t kDefaultRingFrames = 8192;
// Stack scratch for conversion and discard, so neither audio thread allocates.
constexpr std::size_t kScratchSamples = 512;

AndroidAudioConfig normalize_config(AndroidAudioConfig config) {
  if (config.sample_rate == 0U) {
    config.sample_rate = kDefaultSampleRate;
  }
  if (config.channels == 0U) {
    config.channels = kDefaultChannels;
  }
  config.channels = std::min(config.channels, kMaxChannels);
  if (config.ring_capacity_frames == 0U) {
    config.ring_capacity_frames = kDefaultRingFrames;
  }
  return config;
}

} // namespace

struct AndroidAudioSource::Impl {
  explicit Impl(const AndroidAudioConfig& config)
      : sample_rate(config.sample_rate), channels(config.channels),
        max_backlog_frames(config.max_backlog_frames),
        ring(config.ring_capacity_frames * channels) {}

  // Producer only. Converts `frames` frames through a stack buffer and pushes those that fit.
  // `sample_at(frame, channel)` returns the source sample as float.
  template <typename SampleAt> std::size_t push_frames(std::size_t frames, SampleAt sample_at) {
    if (finished.load(std::memory_order_acquire)) {
      return 0;
    }
    push_calls.fetch_add(1U, std::memory_order_relaxed);
    const std::size_t writable = std::min(frames, ring.available_write() / channels);
    std::array<float, kScratchSamples> scratch{};
    const std::size_t batch_frames = scratch.size() / channels;
    std::uint64_t sanitized = 0;

    for (std::size_t done = 0; done < writable;) {
      const std::size_t batch = std::min(batch_frames, writable - done);
      for (std::size_t f = 0; f < batch; ++f) {
        for (std::size_t c = 0; c < channels; ++c) {
          float value = sample_at(done + f, c);
          if (!std::isfinite(value)) {
            value = 0.0F;
            ++sanitized;
          }
          scratch[f * channels + c] = value;
        }
      }
      ring.push(std::span<const float>(scratch.data(), batch * channels));
      done += batch;
    }

    pushed_frames.fetch_add(writable, std::memory_order_relaxed);
    overrun_dropped_frames.fetch_add(frames - writable, std::memory_order_relaxed);
    sanitized_samples.fetch_add(sanitized, std::memory_order_relaxed);
    return writable * channels;
  }

  const std::uint32_t sample_rate;
  const std::size_t channels;
  const std::size_t max_backlog_frames;
  core::AudioRingBuffer ring;

  std::atomic<AndroidCaptureMode> mode{AndroidCaptureMode::None};
  mutable std::mutex reason_mutex;
  std::string reason;
  std::atomic<bool> visualizer_downgrade{false};
  std::atomic<bool> finished{false};

  std::atomic<std::uint64_t> pushed_frames{0};
  std::atomic<std::uint64_t> read_frames{0};
  std::atomic<std::uint64_t> overrun_dropped_frames{0};
  std::atomic<std::uint64_t> stale_dropped_frames{0};
  std::atomic<std::uint64_t> sanitized_samples{0};
  std::atomic<std::uint64_t> mode_switches{0};
  std::atomic<std::uint64_t> push_calls{0};
};

AndroidAudioSource::AndroidAudioSource(AndroidAudioConfig config)
    : impl_(std::make_unique<Impl>(normalize_config(config))) {}

AndroidAudioSource::~AndroidAudioSource() = default;

std::size_t AndroidAudioSource::push_pcm_f32(std::span<const float> interleaved_samples) {
  const std::size_t ch = impl_->channels;
  return impl_->push_frames(interleaved_samples.size() / ch, [&](std::size_t f, std::size_t c) {
    return interleaved_samples[f * ch + c];
  });
}

std::size_t AndroidAudioSource::push_pcm_i16(std::span<const std::int16_t> interleaved_samples) {
  const std::size_t ch = impl_->channels;
  return impl_->push_frames(interleaved_samples.size() / ch, [&](std::size_t f, std::size_t c) {
    return static_cast<float>(interleaved_samples[f * ch + c]) / 32768.0F;
  });
}

std::size_t AndroidAudioSource::push_visualizer_u8(std::span<const std::uint8_t> waveform_u8) {
  return impl_->push_frames(waveform_u8.size(), [&](std::size_t f, std::size_t /*channel*/) {
    return (static_cast<float>(waveform_u8[f]) - 128.0F) / 128.0F;
  });
}

void AndroidAudioSource::set_capture_mode(AndroidCaptureMode mode, std::string reason) {
  std::lock_guard<std::mutex> lock(impl_->reason_mutex);
  impl_->visualizer_downgrade.store(mode == AndroidCaptureMode::VisualizerSession0 &&
                                        !reason.empty() && reason != kDefaultModeReason,
                                    std::memory_order_release);
  impl_->reason = std::move(reason);
  if (impl_->mode.exchange(mode, std::memory_order_acq_rel) != mode) {
    impl_->mode_switches.fetch_add(1U, std::memory_order_relaxed);
  }
}

AndroidCaptureMode AndroidAudioSource::capture_mode() const noexcept {
  return impl_->mode.load(std::memory_order_acquire);
}

std::string AndroidAudioSource::mode_reason() const {
  std::lock_guard<std::mutex> lock(impl_->reason_mutex);
  return impl_->reason;
}

std::string_view AndroidAudioSource::audio_source_label() const noexcept {
  switch (capture_mode()) {
  case AndroidCaptureMode::PlaybackCapture:
    return "AUDIO: PLAYBACK CAPTURE";
  case AndroidCaptureMode::VisualizerSession0:
    return "AUDIO: VISUALIZER(0)";
  case AndroidCaptureMode::Microphone:
    return "AUDIO: MICROPHONE";
  case AndroidCaptureMode::None:
    break;
  }
  return "AUDIO: NONE";
}

std::string_view AndroidAudioSource::status_banner() const noexcept {
  switch (capture_mode()) {
  case AndroidCaptureMode::VisualizerSession0:
    if (impl_->visualizer_downgrade.load(std::memory_order_acquire)) {
      return "FALLBACK: Visualizer API active";
    }
    break;
  case AndroidCaptureMode::Microphone:
    return "FALLBACK: Microphone capture active";
  case AndroidCaptureMode::None:
  case AndroidCaptureMode::PlaybackCapture:
    break;
  }
  return {};
}

void AndroidAudioSource::mark_finished() noexcept {
  impl_->finished.store(true, std::memory_order_release);
}

void AndroidAudioSource::reset_finished() noexcept {
  impl_->finished.store(false, std::memory_order_release);
}

bool AndroidAudioSource::finished() const noexcept {
  return impl_->finished.load(std::memory_order_acquire) &&
         impl_->ring.available_read() < impl_->channels;
}

AndroidAudioStats AndroidAudioSource::stats() const noexcept {
  return {
      .pushed_frames = impl_->pushed_frames.load(std::memory_order_relaxed),
      .read_frames = impl_->read_frames.load(std::memory_order_relaxed),
      .overrun_dropped_frames = impl_->overrun_dropped_frames.load(std::memory_order_relaxed),
      .stale_dropped_frames = impl_->stale_dropped_frames.load(std::memory_order_relaxed),
      .sanitized_samples = impl_->sanitized_samples.load(std::memory_order_relaxed),
      .mode_switches = impl_->mode_switches.load(std::memory_order_relaxed),
      .push_calls = impl_->push_calls.load(std::memory_order_relaxed),
  };
}

ports::AudioSourceInfo AndroidAudioSource::info() const {
  return {"android-capture", impl_->sample_rate, static_cast<std::uint32_t>(impl_->channels)};
}

std::size_t AndroidAudioSource::read(std::span<float> out) {
  const std::size_t ch = impl_->channels;
  const std::size_t requested_frames = out.size() / ch;
  if (requested_frames == 0U) {
    return 0;
  }

  // Latency bounding happens on the consumer side, which keeps the ring single-consumer.
  if (impl_->max_backlog_frames > 0U) {
    const std::size_t keep_frames = std::max(requested_frames, impl_->max_backlog_frames);
    const std::size_t available_frames = impl_->ring.available_read() / ch;
    if (available_frames > keep_frames) {
      std::size_t stale = available_frames - keep_frames;
      impl_->stale_dropped_frames.fetch_add(stale, std::memory_order_relaxed);
      std::array<float, kScratchSamples> discard{};
      const std::size_t batch_frames = discard.size() / ch;
      while (stale > 0U) {
        const std::size_t batch = std::min(batch_frames, stale);
        impl_->ring.pop(std::span<float>(discard.data(), batch * ch));
        stale -= batch;
      }
    }
  }

  const std::size_t popped = impl_->ring.pop(out.first(requested_frames * ch));
  impl_->read_frames.fetch_add(popped / ch, std::memory_order_relaxed);
  return popped;
}

} // namespace spectrae::adapters::audio_android
