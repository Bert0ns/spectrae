#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Pure helpers behind spectrae_triage: static preset complexity, tier rules, deterministic
// sampling, and the manifest.json and timings.json writers. No GL and no projectM, so they build
// and test on every platform.
namespace spectrae::tools::triage {

enum class Tier : std::uint8_t { TvSafe, DesktopOnly, Blocked };

// "tv-safe", "desktop-only", or "blocked".
[[nodiscard]] std::string_view tier_name(Tier tier);

// What a .milk file asks the GPU to do, read from its text alone, so the same file always gets the
// same score whatever machine runs triage.
struct Complexity {
  std::uint32_t warp_shader_lines = 0; // Non-empty warp_N lines (custom warp shader).
  std::uint32_t comp_shader_lines = 0; // Non-empty comp_N lines (custom composite shader).
  std::uint32_t blur_level = 0;        // Highest GetBlurN / sampler_blurN used by a shader, 0-3.
  std::uint32_t per_pixel_lines = 0;   // Non-empty per_pixel_N equations (run per mesh vertex).
  std::uint32_t custom_waves = 0;      // Enabled wavecode_N.
  std::uint32_t wave_point_lines = 0;  // Non-empty per-point equations of enabled waves.
  std::uint32_t shape_instances = 0;   // num_inst summed over enabled shapecode_N (1-1024 each).
  std::uint32_t score = 0;             // Weighted sum, see preset_complexity().
};

// score = (10 + lines) per custom shader + 20 per blur level + 2 per per-pixel line
//       + 8 per enabled custom wave + 1 per per-point line + 2 per shape instance.
// Keys are matched case-insensitively; lines without '=' are ignored.
[[nodiscard]] Complexity preset_complexity(std::string_view milk_text);

struct Thresholds {
  std::uint32_t tv_max_complexity = 100; // Highest complexity score still tv-safe.
  double max_mean_luminance = 0.98;
};

// Deterministic per-preset results: the classifier reads only these.
struct PresetMetrics {
  bool loaded = false;
  std::string render_error; // Set when rendering threw.
  std::size_t frames = 0;   // Frames rendered.
  std::size_t black_frames = 0;
  std::size_t flat_frames = 0;
  std::size_t non_finite_metrics = 0;
  double mean_luminance = 0.0;
  double avg_motion = 0.0;
  std::uint32_t complexity = 0;
  std::optional<int> flashes_per_second; // From FlashMeter, when that pass ran.
};

// Host-dependent CPU times in milliseconds. Advisory only: never part of manifest.json or tiering.
struct PresetTimings {
  double load_ms = 0.0;
  double median_render_ms = 0.0;
};

struct Classification {
  Tier tier = Tier::Blocked;
  std::string reason; // Empty unless blocked.
};

// First failing rule wins: load failure, render error, non-finite metrics, no frames, every frame
// black, mean luminance above the cap, every frame flat, zero motion. Otherwise tv-safe up to the
// TV complexity cap (inclusive), else desktop-only.
[[nodiscard]] Classification classify(const PresetMetrics& metrics, const Thresholds& thresholds);

// Median of `values` (mean of the middle two for an even count), 0 when empty.
[[nodiscard]] double median(std::vector<double> values);

// Sorts `paths`; with 0 < limit < size, keeps `limit` of them picked by a SplitMix64(seed)
// partial Fisher-Yates shuffle over the sorted list, so the subset ignores the input order.
[[nodiscard]] std::vector<std::string> select_sample(std::vector<std::string> paths,
                                                     std::size_t limit, std::uint64_t seed);

struct ManifestEntry {
  std::string id;   // Relative path without the extension.
  std::string name; // File name without the extension.
  std::string path; // Relative to --presets-dir, with forward slashes.
  PresetMetrics metrics;
  PresetTimings timings;
  Classification result;
};

// Fills id, name, and path from a relative path with forward slashes.
[[nodiscard]] ManifestEntry make_entry(std::string_view relative_path);

// Escapes quotes, backslashes, and control characters; UTF-8 passes through.
[[nodiscard]] std::string json_escape(std::string_view text);

// The manifest.json shared with PresetManifestRepository (schema version 1). Holds deterministic
// fields only, so the same presets and options give byte-identical output. Non-finite numbers are
// written as 0. flashes_per_second is left out when it was not measured.
[[nodiscard]] std::string format_manifest_json(std::span<const ManifestEntry> entries);

// Advisory timings.json: per-preset load and median frame CPU time. Varies between runs.
[[nodiscard]] std::string format_timings_json(std::span<const ManifestEntry> entries);

} // namespace spectrae::tools::triage
