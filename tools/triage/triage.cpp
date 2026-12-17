#include "tools/triage/triage.hpp"

#include "core/rng.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <format>
#include <map>
#include <optional>
#include <utility>

namespace spectrae::tools::triage {
namespace {

double finite_or_zero(double value) {
  return std::isfinite(value) ? value : 0.0;
}

Classification blocked(std::string reason) {
  return {Tier::Blocked, std::move(reason)};
}

std::string_view trim(std::string_view text) {
  constexpr std::string_view kSpace = " \t\r\n";
  const std::size_t start = text.find_first_not_of(kSpace);
  if (start == std::string_view::npos) {
    return {};
  }
  return text.substr(start, text.find_last_not_of(kSpace) - start + 1);
}

std::string lower(std::string_view text) {
  std::string out(text);
  std::transform(out.begin(), out.end(), out.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return out;
}

bool is_digit(char c) {
  return c >= '0' && c <= '9';
}

// Matches `key` against `pattern`, where '#' stands for one or more digits. Returns the first digit
// run, or nullopt when the key does not match.
std::optional<std::string_view> match_indexed(std::string_view key, std::string_view pattern) {
  std::optional<std::string_view> first;
  std::size_t k = 0;
  for (const char p : pattern) {
    if (p != '#') {
      if (k >= key.size() || key[k] != p) {
        return std::nullopt;
      }
      ++k;
      continue;
    }
    const std::size_t start = k;
    while (k < key.size() && is_digit(key[k])) {
      ++k;
    }
    if (k == start) {
      return std::nullopt;
    }
    if (!first) {
      first = key.substr(start, k - start);
    }
  }
  return k == key.size() ? first : std::nullopt;
}

double to_number(std::string_view text) {
  double value = 0.0;
  const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
  return ec == std::errc{} && std::isfinite(value) ? value : 0.0;
}

// Shader lines start with a backtick that MilkDrop strips.
bool has_code(std::string_view value) {
  if (value.starts_with('`')) {
    value.remove_prefix(1);
  }
  return !trim(value).empty();
}

std::uint32_t blur_level_in(std::string_view shader_line) {
  const std::string text = lower(shader_line);
  std::uint32_t level = 0;
  for (const std::string_view call : {"getblur", "sampler_blur"}) {
    for (std::size_t pos = text.find(call); pos != std::string::npos;
         pos = text.find(call, pos + 1)) {
      const std::size_t digit = pos + call.size();
      if (digit < text.size() && text[digit] >= '1' && text[digit] <= '3') {
        level = std::max(level, static_cast<std::uint32_t>(text[digit] - '0'));
      }
    }
  }
  return level;
}

} // namespace

Complexity preset_complexity(std::string_view milk_text) {
  struct Wave {
    bool enabled = false;
    std::uint32_t point_lines = 0;
  };
  struct Shape {
    bool enabled = false;
    std::uint32_t instances = 1;
  };
  std::map<std::string, Wave, std::less<>> waves;
  std::map<std::string, Shape, std::less<>> shapes;
  Complexity c;

  while (!milk_text.empty()) {
    const std::size_t eol = milk_text.find('\n');
    const std::string_view line = milk_text.substr(0, eol);
    milk_text.remove_prefix(eol == std::string_view::npos ? milk_text.size() : eol + 1);
    const std::size_t eq = line.find('=');
    if (eq == std::string_view::npos) {
      continue;
    }
    const std::string key = lower(trim(line.substr(0, eq)));
    const std::string_view value = trim(line.substr(eq + 1));

    if (match_indexed(key, "warp_#") || match_indexed(key, "comp_#")) {
      if (has_code(value)) {
        ++(key.starts_with('w') ? c.warp_shader_lines : c.comp_shader_lines);
        c.blur_level = std::max(c.blur_level, blur_level_in(value));
      }
    } else if (match_indexed(key, "per_pixel_#")) {
      c.per_pixel_lines += value.empty() ? 0 : 1;
    } else if (const auto wave = match_indexed(key, "wave_#_per_point#")) {
      waves[std::string(*wave)].point_lines += value.empty() ? 0 : 1;
    } else if (const auto wave_on = match_indexed(key, "wavecode_#_enabled")) {
      waves[std::string(*wave_on)].enabled = to_number(value) != 0.0;
    } else if (const auto shape_on = match_indexed(key, "shapecode_#_enabled")) {
      shapes[std::string(*shape_on)].enabled = to_number(value) != 0.0;
    } else if (const auto shape_n = match_indexed(key, "shapecode_#_num_inst")) {
      // MilkDrop clamps instances to [1, 1024].
      shapes[std::string(*shape_n)].instances =
          static_cast<std::uint32_t>(std::clamp(to_number(value), 1.0, 1024.0));
    }
  }

  for (const auto& [index, wave] : waves) {
    if (wave.enabled) {
      ++c.custom_waves;
      c.wave_point_lines += wave.point_lines;
    }
  }
  for (const auto& [index, shape] : shapes) {
    c.shape_instances += shape.enabled ? shape.instances : 0;
  }
  const auto shader_cost = [](std::uint32_t lines) { return lines > 0 ? 10 + lines : 0; };
  c.score = shader_cost(c.warp_shader_lines) + shader_cost(c.comp_shader_lines) +
            20 * c.blur_level + 2 * c.per_pixel_lines + 8 * c.custom_waves + c.wave_point_lines +
            2 * c.shape_instances;
  return c;
}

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
  if (m.non_finite_metrics > 0 || !std::isfinite(m.mean_luminance) ||
      !std::isfinite(m.avg_motion)) {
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
  return {m.complexity <= t.tv_max_complexity ? Tier::TvSafe : Tier::DesktopOnly, {}};
}

double median(std::vector<double> values) {
  if (values.empty()) {
    return 0.0;
  }
  const std::size_t mid = values.size() / 2;
  std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(mid), values.end());
  const double upper = values[mid];
  if (values.size() % 2 == 1) {
    return upper;
  }
  const double lower_mid =
      *std::max_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(mid));
  return (lower_mid + upper) / 2.0;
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
    const std::string flashes =
        e.metrics.flashes_per_second
            ? std::format("      \"flashes_per_second\": {},\n", *e.metrics.flashes_per_second)
            : "";
    out +=
        std::format("    {{\n"
                    "      \"id\": \"{}\",\n"
                    "      \"name\": \"{}\",\n"
                    "      \"path\": \"{}\",\n"
                    "      \"tier\": \"{}\",\n"
                    "      \"complexity_score\": {},\n"
                    "      \"mean_luminance\": {:.6f},\n"
                    "      \"avg_motion\": {:.6f},\n"
                    "{}"
                    "      \"reason\": \"{}\"\n"
                    "    }}{}\n",
                    json_escape(e.id), json_escape(e.name), json_escape(e.path),
                    tier_name(e.result.tier), e.metrics.complexity,
                    finite_or_zero(e.metrics.mean_luminance), finite_or_zero(e.metrics.avg_motion),
                    flashes, json_escape(e.result.reason), i + 1 < entries.size() ? "," : "");
  }
  out += "  ]\n}\n";
  return out;
}

std::string format_timings_json(std::span<const ManifestEntry> entries) {
  std::string out = "{\n"
                    "  \"version\": 1,\n"
                    "  \"generated_by\": \"spectrae_triage\",\n"
                    "  \"advisory\": \"CPU milliseconds on this host; not used for tiering\",\n"
                    "  \"presets\": [\n";
  for (std::size_t i = 0; i < entries.size(); ++i) {
    const ManifestEntry& e = entries[i];
    out +=
        std::format("    {{ \"id\": \"{}\", \"load_ms\": {:.3f}, \"render_ms\": {:.3f} }}{}\n",
                    json_escape(e.id), finite_or_zero(e.timings.load_ms),
                    finite_or_zero(e.timings.median_render_ms), i + 1 < entries.size() ? "," : "");
  }
  out += "  ]\n}\n";
  return out;
}

} // namespace spectrae::tools::triage
