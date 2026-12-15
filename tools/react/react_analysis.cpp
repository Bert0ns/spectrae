#include "tools/react/react_analysis.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <numeric>
#include <stdexcept>

namespace spectrae::tools::react {
namespace {

constexpr std::uint64_t kPinkNoiseSeed = 0x5350454354524145ULL;
constexpr std::size_t kChannelsRgba = 4;

} // namespace

BeatLagResult compute_best_beat_lag(std::span<const double> motion,
                                    std::span<const std::size_t> beat_frames, std::size_t max_lag) {
  BeatLagResult result{0, 0.0, std::vector<double>(max_lag + 1, 0.0)};
  if (motion.size() <= max_lag + 1 || beat_frames.empty()) {
    return result;
  }

  // Frame 0 has no preceding frame for motion, so evaluate starting at frame 1.
  constexpr std::size_t kEvalStart = 1;
  const std::size_t eval_end = motion.size() - max_lag;
  const std::size_t count = eval_end - kEvalStart;

  std::vector<double> beats(count, 0.0);
  for (const std::size_t frame : beat_frames) {
    if (frame >= kEvalStart && frame < eval_end) {
      beats[frame - kEvalStart] = 1.0;
    }
  }

  const double mean_b =
      std::accumulate(beats.begin(), beats.end(), 0.0) / static_cast<double>(count);
  double sum_sq_b = 0.0;
  for (const double b : beats) {
    const double db = b - mean_b;
    sum_sq_b += db * db;
  }
  if (sum_sq_b <= 0.0) {
    return result;
  }

  for (std::size_t lag = 0; lag <= max_lag; ++lag) {
    double mean_m = 0.0;
    for (std::size_t k = 0; k < count; ++k) {
      mean_m += motion[kEvalStart + k + lag];
    }
    mean_m /= static_cast<double>(count);

    double cov = 0.0;
    double sum_sq_m = 0.0;
    for (std::size_t k = 0; k < count; ++k) {
      const double db = beats[k] - mean_b;
      const double dm = motion[kEvalStart + k + lag] - mean_m;
      cov += db * dm;
      sum_sq_m += dm * dm;
    }

    const double corr = sum_sq_m > 1e-18 ? cov / std::sqrt(sum_sq_b * sum_sq_m) : 0.0;
    result.correlations[lag] = corr;
    if (lag == 0 || corr > result.best_correlation) {
      result.best_correlation = corr;
      result.best_lag = lag;
    }
  }

  return result;
}

std::vector<std::size_t> sample_even_indices(std::size_t total_frames, std::size_t sample_count) {
  if (total_frames == 0 || sample_count == 0) {
    return {};
  }
  if (sample_count == 1 || total_frames == 1) {
    return {0};
  }
  if (sample_count >= total_frames) {
    std::vector<std::size_t> all(total_frames);
    std::iota(all.begin(), all.end(), 0);
    return all;
  }

  std::vector<std::size_t> indices;
  indices.reserve(sample_count);
  for (std::size_t i = 0; i < sample_count; ++i) {
    indices.push_back((i * (total_frames - 1)) / (sample_count - 1));
  }
  return indices;
}

adapters::render_gl::ImageBuffer
stitch_horizontal_filmstrip(std::span<const adapters::render_gl::ImageBuffer> frames) {
  if (frames.empty()) {
    throw std::invalid_argument("stitch_horizontal_filmstrip: no frames provided");
  }
  const std::uint32_t frame_w = frames.front().width;
  const std::uint32_t frame_h = frames.front().height;
  if (frame_w == 0 || frame_h == 0) {
    throw std::invalid_argument("stitch_horizontal_filmstrip: empty frame dimensions");
  }

  const std::size_t frame_row_bytes = std::size_t{frame_w} * kChannelsRgba;
  const std::size_t expected_bytes = frame_row_bytes * frame_h;
  for (const auto& frame : frames) {
    if (frame.width != frame_w || frame.height != frame_h || frame.rgba.size() != expected_bytes) {
      throw std::invalid_argument("stitch_horizontal_filmstrip: mismatched frame dimensions");
    }
  }

  adapters::render_gl::ImageBuffer strip;
  strip.width = frame_w * static_cast<std::uint32_t>(frames.size());
  strip.height = frame_h;
  strip.rgba.resize(expected_bytes * frames.size());

  const std::size_t strip_row_bytes = std::size_t{strip.width} * kChannelsRgba;
  for (std::uint32_t y = 0; y < frame_h; ++y) {
    for (std::size_t f = 0; f < frames.size(); ++f) {
      const auto src = frames[f].rgba.begin() + static_cast<std::ptrdiff_t>(y * frame_row_bytes);
      const auto dst = strip.rgba.begin() +
                       static_cast<std::ptrdiff_t>(y * strip_row_bytes + f * frame_row_bytes);
      std::copy_n(src, frame_row_bytes, dst);
    }
  }
  return strip;
}

std::vector<FixtureSpec> default_fixture_specs() {
  return {
      {"silence", false},   {"click_120bpm", true}, {"bass_drop", true},
      {"pink_noise", true}, {"freq_sweep", true},
  };
}

core::WavData generate_fixture_wav(std::string_view name, std::uint32_t frames,
                                   std::uint32_t sample_rate, std::uint32_t channels) {
  const core::SignalFormat fmt{sample_rate, channels, static_cast<double>(frames) / 60.0};
  if (name == "silence") {
    return core::generate_silence(fmt);
  }
  if (name == "click_120bpm") {
    return core::generate_click_track(fmt, 120.0);
  }
  if (name == "bass_drop") {
    return core::generate_bass_drop(fmt);
  }
  if (name == "pink_noise") {
    return core::generate_pink_noise(fmt, kPinkNoiseSeed);
  }
  if (name == "freq_sweep") {
    return core::generate_sweep(fmt, 20.0, 20000.0);
  }
  throw std::invalid_argument("unknown fixture: " + std::string(name));
}

std::vector<std::filesystem::path> write_react_fixtures(const std::filesystem::path& dir,
                                                        std::uint32_t frames,
                                                        std::uint32_t sample_rate,
                                                        std::uint32_t channels) {
  std::filesystem::create_directories(dir);
  std::vector<std::filesystem::path> paths;
  for (const FixtureSpec& spec : default_fixture_specs()) {
    const core::WavData wav = generate_fixture_wav(spec.name, frames, sample_rate, channels);
    const std::vector<std::byte> encoded = core::encode_wav(wav, core::WavSampleFormat::Pcm16);
    const std::filesystem::path path = dir / (spec.name + ".wav");
    std::ofstream out(path, std::ios::binary);
    if (!out) {
      throw std::runtime_error("failed to open fixture path for writing: " + path.string());
    }
    out.write(reinterpret_cast<const char*>(encoded.data()),
              static_cast<std::streamsize>(encoded.size()));
    if (!out) {
      throw std::runtime_error("failed to write fixture: " + path.string());
    }
    paths.push_back(path);
  }
  return paths;
}

std::string slugify_preset(std::string_view preset_id) {
  std::string out;
  out.reserve(preset_id.size());
  for (const char ch : preset_id) {
    const unsigned char u = static_cast<unsigned char>(ch);
    out.push_back((std::isalnum(u) != 0 || ch == '-' || ch == '_') ? ch : '_');
  }
  return out;
}

} // namespace spectrae::tools::react
