#include "tools/triage/triage.hpp"

#include "core/rng.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <utility>

namespace spectrae::tools::triage {
namespace {

double finite_or_zero(double value) {
  return std::isfinite(value) ? value : 0.0;
}

Classification blocked(std::string reason) {
  return {Tier::Blocked, std::move(reason)};
}

} // namespace

std::string_view tier_name(Tier tier) {
  switch (tier) {
  case Tier::TvSafe:
    return "tv-safe";
  case Tier::DesktopOnly:
    return "desktop-only";
  case Tier::Blocked:
    break;
  }
  return "blocked";
}

Classification classify(const PresetMetrics& m, const Thresholds& t) {
  if (!m.loaded) {
    return blocked("load failed");
  }
  if (!m.render_error.empty()) {
    return blocked("render error: " + m.render_error);
  }
  if (m.non_finite_metrics > 0 || !std::isfinite(m.load_ms) || !std::isfinite(m.avg_render_ms) ||
      !std::isfinite(m.mean_luminance) || !std::isfinite(m.avg_motion)) {
    return blocked("non-finite metrics");
  }
  if (m.frames == 0) {
    return blocked("no frames rendered");
  }
  if (m.black_frames >= m.frames) {
    return blocked("all frames black");
  }
  if (m.mean_luminance > t.max_mean_luminance) {
    return blocked(std::format("blown out: mean luminance {:.3f} > {:.3f}", m.mean_luminance,
                               t.max_mean_luminance));
  }
  if (m.flat_frames >= m.frames) {
    return blocked("flat: every frame is a single color");
  }
  if (m.avg_motion <= 0.0) {
    return blocked("frozen: no motion between frames");
  }
  if (m.avg_render_ms > t.desktop_budget_ms) {
    return blocked(std::format("too slow: {:.3f} ms > {:.3f} ms desktop budget", m.avg_render_ms,
                               t.desktop_budget_ms));
  }
  return {m.avg_render_ms <= t.tv_budget_ms ? Tier::TvSafe : Tier::DesktopOnly, {}};
}

std::vector<std::string> select_sample(std::vector<std::string> paths, std::size_t limit,
                                       std::uint64_t seed) {
  std::sort(paths.begin(), paths.end());
  if (limit == 0 || limit >= paths.size()) {
    return paths;
  }
  core::SplitMix64 rng(seed);
  for (std::size_t i = 0; i < limit; ++i) {
    std::swap(paths[i], paths[i + rng.next_index(paths.size() - i)]);
  }
  paths.resize(limit);
  std::sort(paths.begin(), paths.end());
  return paths;
}

ManifestEntry make_entry(std::string_view relative_path) {
  ManifestEntry entry;
  entry.path = relative_path;
  const std::size_t slash = relative_path.rfind('/');
  const std::size_t name_start = slash == std::string_view::npos ? 0 : slash + 1;
  const std::size_t dot = relative_path.rfind('.');
  const std::size_t end =
      dot == std::string_view::npos || dot <= name_start ? relative_path.size() : dot;
  entry.id = relative_path.substr(0, end);
  entry.name = relative_path.substr(name_start, end - name_start);
  return entry;
}

std::string json_escape(std::string_view text) {
  std::string out;
  out.reserve(text.size() + 2);
  for (const char ch : text) {
    switch (ch) {
    case '"':
      out += "\\\"";
      break;
    case '\\':
      out += "\\\\";
      break;
    case '\n':
      out += "\\n";
      break;
    case '\r':
      out += "\\r";
      break;
    case '\t':
      out += "\\t";
      break;
    default:
      if (static_cast<unsigned char>(ch) < 0x20) {
        out += std::format("\\u{:04x}", static_cast<unsigned>(static_cast<unsigned char>(ch)));
      } else {
        out.push_back(ch);
      }
    }
  }
  return out;
}

std::string format_manifest_json(std::span<const ManifestEntry> entries) {
  std::size_t counts[3] = {0, 0, 0};
  for (const ManifestEntry& e : entries) {
    ++counts[static_cast<std::size_t>(e.result.tier)];
  }
  std::string out = std::format("{{\n"
                                "  \"version\": 1,\n"
                                "  \"generated_by\": \"spectrae_triage\",\n"
                                "  \"counts\": {{ \"tv_safe\": {}, \"desktop_only\": {}, "
                                "\"blocked\": {} }},\n"
                                "  \"presets\": [\n",
                                counts[0], counts[1], counts[2]);
  for (std::size_t i = 0; i < entries.size(); ++i) {
    const ManifestEntry& e = entries[i];
    out += std::format(
        "    {{\n"
        "      \"id\": \"{}\",\n"
        "      \"name\": \"{}\",\n"
        "      \"path\": \"{}\",\n"
        "      \"tier\": \"{}\",\n"
        "      \"load_ms\": {:.3f},\n"
        "      \"avg_render_ms\": {:.3f},\n"
        "      \"mean_luminance\": {:.6f},\n"
        "      \"avg_motion\": {:.6f},\n"
        "      \"reason\": \"{}\"\n"
        "    }}{}\n",
        json_escape(e.id), json_escape(e.name), json_escape(e.path), tier_name(e.result.tier),
        finite_or_zero(e.metrics.load_ms), finite_or_zero(e.metrics.avg_render_ms),
        finite_or_zero(e.metrics.mean_luminance), finite_or_zero(e.metrics.avg_motion),
        json_escape(e.result.reason), i + 1 < entries.size() ? "," : "");
  }
  out += "  ]\n}\n";
  return out;
}

} // namespace spectrae::tools::triage
