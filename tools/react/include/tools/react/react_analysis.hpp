#pragma once

#include "adapters/render_gl/image_buffer.hpp"
#include "core/wav.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace spectrae::tools::react {

inline constexpr double kMinBeatCorrelation = 0.5;

struct BeatLagResult {
  std::size_t best_lag = 0;
  double best_correlation = 0.0;
  std::vector<double> correlations;
};

// Cross-correlates per-frame motion values against known beat frame indices for lags 0..max_lag.
[[nodiscard]] BeatLagResult compute_best_beat_lag(std::span<const double> motion,
                                                  std::span<const std::size_t> beat_frames,
                                                  std::size_t max_lag = 4);

// Returns evenly spaced frame indices across [0, total_frames).
[[nodiscard]] std::vector<std::size_t> sample_even_indices(std::size_t total_frames,
                                                           std::size_t sample_count);

// Stitches non-empty frames of identical dimensions side-by-side into one RGBA8 ImageBuffer.
[[nodiscard]] adapters::render_gl::ImageBuffer
stitch_horizontal_filmstrip(std::span<const adapters::render_gl::ImageBuffer> frames);

struct FixtureSpec {
  std::string name;
  bool expect_active = true;
};

[[nodiscard]] std::vector<FixtureSpec> default_fixture_specs();

[[nodiscard]] core::WavData generate_fixture_wav(std::string_view name, std::uint32_t frames,
                                                 std::uint32_t sample_rate = 48000,
                                                 std::uint32_t channels = 2);

[[nodiscard]] std::vector<std::filesystem::path>
write_react_fixtures(const std::filesystem::path& dir, std::uint32_t frames,
                     std::uint32_t sample_rate = 48000, std::uint32_t channels = 2);

[[nodiscard]] std::string slugify_preset(std::string_view preset_id);

} // namespace spectrae::tools::react
