#include "core/audio_features.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <numbers>

namespace spectrae::core {
namespace {

constexpr float kBeatThreshold = 1.5F;      // Energy ratio over the running average.
constexpr float kMinBeatEnergy = 1.0e-4F;   // Mean square; ignores near-silence (RMS 0.01).
constexpr double kRefractorySeconds = 0.25; // Caps detection at 240 BPM.
constexpr double kAverageSeconds = 1.0;     // Time constant of the running energy average.
constexpr double kMinIntervalSeconds = 0.25;
constexpr double kMaxIntervalSeconds = 2.0;
constexpr std::size_t kMaxIntervals = 8;

float band_rms(std::span<const float> magnitudes, double bin_hz, double low_hz, double high_hz) {
  double sum = 0.0;
  std::size_t count = 0;
  for (std::size_t bin = 0; bin < magnitudes.size(); ++bin) {
    const double hz = static_cast<double>(bin) * bin_hz;
    if (hz >= low_hz && hz < high_hz) {
      sum += static_cast<double>(magnitudes[bin]) * magnitudes[bin];
      ++count;
    }
  }
  return count == 0 ? 0.0F : static_cast<float>(std::sqrt(sum / static_cast<double>(count)));
}

} // namespace

AudioAnalyzer::AudioAnalyzer(std::size_t fft_size) {
  const std::size_t n = std::bit_ceil(std::max<std::size_t>(fft_size, 2));
  const unsigned bits = static_cast<unsigned>(std::countr_zero(n));

  window_.assign(n, 0.0F);
  fft_.resize(n);
  hann_.resize(n);
  bit_reverse_.resize(n);
  twiddles_.resize(n / 2);

  for (std::size_t i = 0; i < n; ++i) {
    const double phase = 2.0 * std::numbers::pi * static_cast<double>(i) / static_cast<double>(n);
    hann_[i] = static_cast<float>(0.5 - 0.5 * std::cos(phase));
    hann_sum_ += hann_[i];

    std::size_t reversed = 0;
    for (unsigned b = 0; b < bits; ++b) {
      reversed |= ((i >> b) & 1U) << (bits - 1 - b);
    }
    bit_reverse_[i] = reversed;
  }
  for (std::size_t k = 0; k < n / 2; ++k) {
    const double angle = -2.0 * std::numbers::pi * static_cast<double>(k) / static_cast<double>(n);
    twiddles_[k] = {static_cast<float>(std::cos(angle)), static_cast<float>(std::sin(angle))};
  }
  snapshot_.magnitudes.assign(n / 2, 0.0F);
}

const SpectrumSnapshot& AudioAnalyzer::process(const AudioFrame& frame) {
  snapshot_.beat_detected = false;
  snapshot_.beat_energy = 0.0F;
  if (frame.sample_rate == 0 || frame.interleaved_pcm.empty()) {
    return snapshot_;
  }
  push_mono(frame);
  if (mono_.empty()) {
    return snapshot_;
  }

  double sum_squares = 0.0;
  for (const float sample : mono_) {
    sum_squares += static_cast<double>(sample) * sample;
  }
  const double mean_square = sum_squares / static_cast<double>(mono_.size());
  snapshot_.rms = static_cast<float>(std::sqrt(mean_square));

  compute_spectrum(frame.sample_rate);

  const double block_seconds =
      static_cast<double>(mono_.size()) / static_cast<double>(frame.sample_rate);
  detect_beat(static_cast<float>(mean_square), block_seconds);
  elapsed_seconds_ += block_seconds;
  return snapshot_;
}

void AudioAnalyzer::reset() {
  std::fill(window_.begin(), window_.end(), 0.0F);
  elapsed_seconds_ = 0.0;
  average_energy_ = 0.0F;
  has_beat_ = false;
  last_beat_seconds_ = 0.0;
  intervals_.clear();
  snapshot_ = SpectrumSnapshot{};
  snapshot_.magnitudes.assign(window_.size() / 2, 0.0F);
}

void AudioAnalyzer::push_mono(const AudioFrame& frame) {
  const std::size_t channels = std::max<std::size_t>(frame.channels, 1);
  const std::size_t frames = frame.interleaved_pcm.size() / channels;
  mono_.resize(frames);
  for (std::size_t i = 0; i < frames; ++i) {
    float sum = 0.0F;
    for (std::size_t c = 0; c < channels; ++c) {
      const float s = frame.interleaved_pcm[i * channels + c];
      sum += std::isfinite(s) ? s : 0.0F; // NaN/Inf would poison the running energy average.
    }
    mono_[i] = sum / static_cast<float>(channels);
  }

  const std::size_t n = window_.size();
  if (frames >= n) {
    std::copy(mono_.end() - static_cast<std::ptrdiff_t>(n), mono_.end(), window_.begin());
  } else {
    std::shift_left(window_.begin(), window_.end(), static_cast<std::ptrdiff_t>(frames));
    std::copy(mono_.begin(), mono_.end(), window_.end() - static_cast<std::ptrdiff_t>(frames));
  }
}

void AudioAnalyzer::compute_spectrum(std::uint32_t sample_rate) {
  const std::size_t n = window_.size();
  for (std::size_t i = 0; i < n; ++i) {
    fft_[bit_reverse_[i]] = {window_[i] * hann_[i], 0.0F};
  }
  // Iterative radix-2 Cooley-Tukey.
  for (std::size_t len = 2; len <= n; len <<= 1) {
    const std::size_t half = len / 2;
    const std::size_t stride = n / len;
    for (std::size_t start = 0; start < n; start += len) {
      for (std::size_t j = 0; j < half; ++j) {
        const std::complex<float> even = fft_[start + j];
        const std::complex<float> odd = fft_[start + j + half] * twiddles_[j * stride];
        fft_[start + j] = even + odd;
        fft_[start + j + half] = even - odd;
      }
    }
  }

  const float scale = 2.0F / hann_sum_;
  for (std::size_t bin = 0; bin < snapshot_.magnitudes.size(); ++bin) {
    snapshot_.magnitudes[bin] = std::abs(fft_[bin]) * scale;
  }

  const double bin_hz = static_cast<double>(sample_rate) / static_cast<double>(n);
  snapshot_.bass = band_rms(snapshot_.magnitudes, bin_hz, 20.0, 250.0);
  snapshot_.mid = band_rms(snapshot_.magnitudes, bin_hz, 250.0, 2000.0);
  snapshot_.treble = band_rms(snapshot_.magnitudes, bin_hz, 2000.0, 16000.0);
}

void AudioAnalyzer::detect_beat(float block_energy, double block_seconds) {
  const float strength = block_energy / std::max(average_energy_, kMinBeatEnergy);
  snapshot_.beat_energy = strength;

  const bool cooled_down =
      !has_beat_ || elapsed_seconds_ - last_beat_seconds_ >= kRefractorySeconds;
  if (block_energy > kMinBeatEnergy && strength > kBeatThreshold && cooled_down) {
    snapshot_.beat_detected = true;
    if (has_beat_) {
      const double interval = elapsed_seconds_ - last_beat_seconds_;
      if (interval >= kMinIntervalSeconds && interval <= kMaxIntervalSeconds) {
        intervals_.push_back(interval);
        if (intervals_.size() > kMaxIntervals) {
          intervals_.erase(intervals_.begin());
        }
        std::array<double, kMaxIntervals> sorted{};
        const auto last = std::copy(intervals_.begin(), intervals_.end(), sorted.begin());
        const auto middle = sorted.begin() + (last - sorted.begin()) / 2;
        std::nth_element(sorted.begin(), middle, last);
        snapshot_.estimated_bpm = static_cast<float>(60.0 / *middle);
      }
    }
    has_beat_ = true;
    last_beat_seconds_ = elapsed_seconds_;
  }

  const double alpha = 1.0 - std::exp(-block_seconds / kAverageSeconds);
  average_energy_ += static_cast<float>(alpha * (block_energy - average_energy_));
}

} // namespace spectrae::core
