#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Pure helpers behind spectrae_triage: tier rules, deterministic sampling, and the manifest.json
// writer. No GL and no projectM, so they build and test on every platform.
namespace spectrae::tools::triage {

enum class Tier : std::uint8_t { TvSafe, DesktopOnly, Blocked };

// "tv-safe", "desktop-only", or "blocked".
[[nodiscard]] std::string_view tier_name(Tier tier);

// Render-cost budgets are average milliseconds per frame on llvmpipe at the triage resolution, so
// they rank presets relative to each other rather than predict device frame times.
struct Thresholds {
  double tv_budget_ms = 15.0;
  double desktop_budget_ms = 60.0;
  double max_mean_luminance = 0.98;
};

struct PresetMetrics {
  bool loaded = false;
  std::string render_error; // Set when rendering threw.
  std::size_t frames = 0;   // Frames rendered.
  std::size_t black_frames = 0;
  std::size_t flat_frames = 0;
  std::size_t non_finite_metrics = 0;
  double load_ms = 0.0;
  double avg_render_ms = 0.0;
  double mean_luminance = 0.0;
  double avg_motion = 0.0;
};

struct Classification {
  Tier tier = Tier::Blocked;
  std::string reason; // Empty unless blocked.
};

// First failing rule wins: load failure, render error, non-finite metrics, no frames, every frame
// black, mean luminance above the cap, every frame flat, zero motion, cost above the desktop
// budget. Otherwise tv-safe up to the TV budget (inclusive), else desktop-only.
[[nodiscard]] Classification classify(const PresetMetrics& metrics, const Thresholds& thresholds);

// Sorts `paths`; with 0 < limit < size, keeps `limit` of them picked by a SplitMix64(seed)
// partial Fisher-Yates shuffle over the sorted list, so the subset ignores the input order.
[[nodiscard]] std::vector<std::string> select_sample(std::vector<std::string> paths,
                                                     std::size_t limit, std::uint64_t seed);

struct ManifestEntry {
  std::string id;   // Relative path without the extension.
  std::string name; // File name without the extension.
  std::string path; // Relative path with forward slashes.
  PresetMetrics metrics;
  Classification result;
};

// Fills id, name, and path from a relative path with forward slashes.
[[nodiscard]] ManifestEntry make_entry(std::string_view relative_path);

// Escapes quotes, backslashes, and control characters; UTF-8 passes through.
[[nodiscard]] std::string json_escape(std::string_view text);

// The manifest.json shared with PresetManifestRepository (schema version 1). Non-finite numbers
// are written as 0.
[[nodiscard]] std::string format_manifest_json(std::span<const ManifestEntry> entries);

} // namespace spectrae::tools::triage
