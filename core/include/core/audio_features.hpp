#pragma once

#include <complex>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace spectrae::core {

// A block of interleaved PCM handed to the analyzer, typically one render frame's worth.
struct AudioFrame {
  std::span<const float> interleaved_pcm;
  std::uint32_t sample_rate = 48000;
  std::uint32_t channels = 2;
};

struct SpectrumSnapshot {
  // Amplitude per FFT bin (fft_size / 2 bins). A full-scale sine centred on a bin reads ~1.0.
  std::vector<float> magnitudes;
  // RMS of bin magnitudes in 20-250 Hz, 250-2000 Hz, and 2000-16000 Hz.
  float bass = 0.0F;
  float mid = 0.0F;
  float treble = 0.0F;
  // RMS of the newest block (mono downmix).
  float rms = 0.0F;
  bool beat_detected = false;
  // Onset strength: newest block energy divided by the running average energy.
  float beat_energy = 0.0F;
  // Beats per minute from the median of recent inter-beat intervals, 0 until two beats are seen.
  float estimated_bpm = 0.0F;
};

// Turns PCM blocks into spectrum, band energies, and beats. Time is derived from the number of
// samples processed, so identical input always produces identical output.
class AudioAnalyzer {
public:
  // fft_size must be a power of two (rounded up otherwise, minimum 2).
  explicit AudioAnalyzer(std::size_t fft_size = 1024);

  const SpectrumSnapshot& process(const AudioFrame& frame);
  void reset();

  [[nodiscard]] const SpectrumSnapshot& snapshot() const {
    return snapshot_;
  }

  [[nodiscard]] std::size_t fft_size() const {
    return window_.size();
  }

private:
  void push_mono(const AudioFrame& frame);
  void compute_spectrum(std::uint32_t sample_rate);
  void detect_beat(float block_energy, double block_seconds);

  std::vector<float> window_; // Latest fft_size mono samples, oldest first.
  std::vector<float> hann_;
  std::vector<float> mono_; // Scratch: newest block downmixed.
  std::vector<std::complex<float>> fft_;
  std::vector<std::complex<float>> twiddles_;
  std::vector<std::size_t> bit_reverse_;
  float hann_sum_ = 0.0F;

  double elapsed_seconds_ = 0.0;
  float average_energy_ = 0.0F;
  bool has_beat_ = false;
  double last_beat_seconds_ = 0.0;
  std::vector<double> intervals_; // Recent inter-beat intervals, oldest first.

  SpectrumSnapshot snapshot_;
};

} // namespace spectrae::core
