#include "tools/triage/thumbnail.hpp"

#include "core/rng.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <numbers>

namespace spectrae::tools::triage {
namespace {

constexpr double kMinLuminance = 0.1;
constexpr double kMaxLuminance = 0.7;

double sine(double frequency_hz, double t) {
  return std::sin(2.0 * std::numbers::pi * frequency_hz * t);
}

// A soft sawtooth: the first four harmonics at 1/n.
double soft_saw(double frequency_hz, double t) {
  double value = 0.0;
  for (int n = 1; n <= 4; ++n) {
    value += sine(frequency_hz * n, t) / n;
  }
  return value;
}

} // namespace

FrameStats frame_stats(std::span<const std::uint8_t> rgba) {
  const std::size_t pixels = rgba.size() / 4;
  if (pixels == 0) {
    return {};
  }
  double sum = 0.0;
  double sum_squares = 0.0;
  for (std::size_t i = 0; i < pixels; ++i) {
    const double luma =
        (0.2126 * rgba[i * 4] + 0.7152 * rgba[i * 4 + 1] + 0.0722 * rgba[i * 4 + 2]) / 255.0;
    sum += luma;
    sum_squares += luma * luma;
  }
  const double mean = sum / static_cast<double>(pixels);
  const double variance = sum_squares / static_cast<double>(pixels) - mean * mean;
  return {mean, std::sqrt(std::max(0.0, variance))};
}

double thumbnail_score(const FrameStats& stats) {
  const double outside =
      std::max({0.0, kMinLuminance - stats.mean_luminance, stats.mean_luminance - kMaxLuminance});
  return stats.contrast / (1.0 + 20.0 * outside);
}

std::string_view thumbnail_warning(const FrameStats& stats) {
  if (stats.mean_luminance < 0.03) {
    return "almost black";
  }
  if (stats.mean_luminance > 0.92) {
    return "almost white";
  }
  if (stats.contrast < 0.03) {
    return "almost flat";
  }
  return {};
}

core::WavData generate_thumbnail_music(const core::SignalFormat& format) {
  constexpr double kBeatSeconds = 0.5;
  constexpr double kBarSeconds = 4.0 * kBeatSeconds;
  // A minor, F major, C major, G major.
  constexpr std::array<double, 4> kBassHz = {55.00, 43.65, 65.41, 49.00};
  constexpr std::array<std::array<double, 3>, 4> kChordHz = {{
      {220.00, 261.63, 329.63},
      {174.61, 220.00, 261.63},
      {196.00, 261.63, 329.63},
      {196.00, 246.94, 293.66},
  }};

  core::WavData wav = core::generate_silence(format);
  const double rate = static_cast<double>(wav.sample_rate);
  core::SplitMix64 rng(1);
  for (std::size_t i = 0; i < wav.frame_count(); ++i) {
    const double t = static_cast<double>(i) / rate;
    const double in_beat = std::fmod(t, kBeatSeconds);
    const double in_half_beat = std::fmod(t, kBeatSeconds / 2.0);
    const double in_bar = std::fmod(t, kBarSeconds);
    const std::size_t bar = static_cast<std::size_t>(t / kBarSeconds) % kBassHz.size();

    // The kick's pitch falls from 150 Hz to 50 Hz; its phase is the integral of that sweep.
    const double kick_cycles = 50.0 * in_beat + 100.0 * 0.03 * (1.0 - std::exp(-in_beat / 0.03));
    const double kick = std::sin(2.0 * std::numbers::pi * kick_cycles) * std::exp(-in_beat / 0.12);
    const double bass = soft_saw(kBassHz[bar], in_bar) * std::exp(-in_half_beat / 0.2);
    const double noise = rng.next_unit_float() * 2.0 - 1.0;
    const double hat = in_beat >= kBeatSeconds / 2.0 ? noise * std::exp(-in_half_beat / 0.03) : 0.0;

    for (std::size_t channel = 0; channel < wav.channels; ++channel) {
      const double detune = channel % 2 == 0 ? 0.997 : 1.003;
      double chord = 0.0;
      for (const double frequency : kChordHz[bar]) {
        chord += soft_saw(frequency * detune, in_bar);
      }
      const double mix = 0.6 * kick + 0.22 * bass + 0.08 * chord + 0.12 * hat;
      wav.samples[i * wav.channels + channel] = static_cast<float>(std::tanh(mix));
    }
  }
  return wav;
}

} // namespace spectrae::tools::triage
