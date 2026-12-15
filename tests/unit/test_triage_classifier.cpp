#include "tools/triage/triage.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <limits>
#include <string>
#include <vector>

namespace spectrae::tools::triage {
namespace {

// A preset that rendered fine and cheaply.
PresetMetrics healthy() {
  PresetMetrics m;
  m.loaded = true;
  m.frames = 30;
  m.load_ms = 12.0;
  m.avg_render_ms = 4.0;
  m.mean_luminance = 0.3;
  m.avg_motion = 0.05;
  return m;
}

TEST_CASE("Triage names tiers as the manifest spells them", "[triage]") {
  CHECK(tier_name(Tier::TvSafe) == "tv-safe");
  CHECK(tier_name(Tier::DesktopOnly) == "desktop-only");
  CHECK(tier_name(Tier::Blocked) == "blocked");
}

TEST_CASE("Triage splits healthy presets by render cost", "[triage]") {
  const Thresholds t{15.0, 60.0};
  PresetMetrics m = healthy();

  m.avg_render_ms = 15.0;
  Classification c = classify(m, t);
  CHECK(c.tier == Tier::TvSafe);
  CHECK(c.reason.empty());

  m.avg_render_ms = 15.01;
  c = classify(m, t);
  CHECK(c.tier == Tier::DesktopOnly);
  CHECK(c.reason.empty());

  m.avg_render_ms = 60.0;
  CHECK(classify(m, t).tier == Tier::DesktopOnly);

  m.avg_render_ms = 60.5;
  c = classify(m, t);
  CHECK(c.tier == Tier::Blocked);
  CHECK(c.reason == "too slow: 60.500 ms > 60.000 ms desktop budget");
}

TEST_CASE("Triage blocks broken presets with a reason", "[triage]") {
  const Thresholds t;
  auto blocked_reason = [&](const PresetMetrics& m) {
    const Classification c = classify(m, t);
    CHECK(c.tier == Tier::Blocked);
    return c.reason;
  };

  PresetMetrics m = healthy();
  m.loaded = false;
  CHECK(blocked_reason(m) == "load failed");

  m = healthy();
  m.render_error = "GL: draw failed";
  CHECK(blocked_reason(m) == "render error: GL: draw failed");

  m = healthy();
  m.non_finite_metrics = 1;
  CHECK(blocked_reason(m) == "non-finite metrics");

  m = healthy();
  m.avg_render_ms = std::numeric_limits<double>::quiet_NaN();
  CHECK(blocked_reason(m) == "non-finite metrics");

  m = healthy();
  m.frames = 0;
  CHECK(blocked_reason(m) == "no frames rendered");

  m = healthy();
  m.black_frames = m.frames;
  CHECK(blocked_reason(m) == "all frames black");

  m = healthy();
  m.mean_luminance = 0.985;
  CHECK(blocked_reason(m) == "blown out: mean luminance 0.985 > 0.980");

  m = healthy();
  m.flat_frames = m.frames;
  CHECK(blocked_reason(m) == "flat: every frame is a single color");

  m = healthy();
  m.avg_motion = 0.0;
  CHECK(blocked_reason(m) == "frozen: no motion between frames");
}

TEST_CASE("Triage tolerates some black or flat frames", "[triage]") {
  PresetMetrics m = healthy();
  m.black_frames = m.frames - 1;
  m.flat_frames = m.frames - 1;
  CHECK(classify(m, {}).tier == Tier::TvSafe);
}

TEST_CASE("Triage sampling is deterministic and sorted", "[triage]") {
  std::vector<std::string> paths;
  for (int i = 0; i < 50; ++i) {
    paths.push_back("dir/preset_" + std::to_string(100 + i) + ".milk");
  }
  std::vector<std::string> shuffled(paths.rbegin(), paths.rend());

  SECTION("limit 0 or above the size keeps everything, sorted") {
    CHECK(select_sample(shuffled, 0, 7) == paths);
    CHECK(select_sample(shuffled, 500, 7) == paths);
  }

  SECTION("a seeded limit picks the same subset whatever the input order") {
    const std::vector<std::string> a = select_sample(paths, 10, 42);
    const std::vector<std::string> b = select_sample(shuffled, 10, 42);
    CHECK(a.size() == 10);
    CHECK(a == b);
    CHECK(std::is_sorted(a.begin(), a.end()));
    CHECK(std::adjacent_find(a.begin(), a.end()) == a.end());
    for (const std::string& p : a) {
      CHECK(std::find(paths.begin(), paths.end(), p) != paths.end());
    }
  }

  SECTION("different seeds pick different subsets") {
    CHECK(select_sample(paths, 10, 1) != select_sample(paths, 10, 2));
  }
}

TEST_CASE("Triage derives id and name from the relative path", "[triage]") {
  const ManifestEntry e = make_entry("Dir A/Sub/Cool \"Preset\".milk");
  CHECK(e.id == "Dir A/Sub/Cool \"Preset\"");
  CHECK(e.name == "Cool \"Preset\"");
  CHECK(e.path == "Dir A/Sub/Cool \"Preset\".milk");

  const ManifestEntry flat = make_entry("top.milk");
  CHECK(flat.id == "top");
  CHECK(flat.name == "top");
}

TEST_CASE("Triage escapes JSON strings", "[triage]") {
  CHECK(json_escape("plain") == "plain");
  CHECK(json_escape("a\"b\\c") == "a\\\"b\\\\c");
  CHECK(json_escape("tab\tnl\ncr\r") == "tab\\tnl\\ncr\\r");
  CHECK(json_escape(std::string("x\x01y", 3)) == "x\\u0001y");
  CHECK(json_escape("caf\xc3\xa9") == "caf\xc3\xa9");
}

TEST_CASE("Triage writes the shared manifest schema", "[triage]") {
  ManifestEntry ok = make_entry("a/ok.milk");
  ok.metrics = healthy();
  ok.result = classify(ok.metrics, {});
  ManifestEntry bad = make_entry("b/\"bad\".milk");
  bad.metrics.loaded = false;
  bad.metrics.avg_render_ms = std::numeric_limits<double>::infinity();
  bad.result = classify(bad.metrics, {});

  const std::vector<ManifestEntry> entries{ok, bad};
  const std::string json = format_manifest_json(entries);
  CHECK(json == R"({
  "version": 1,
  "generated_by": "spectrae_triage",
  "counts": { "tv_safe": 1, "desktop_only": 0, "blocked": 1 },
  "presets": [
    {
      "id": "a/ok",
      "name": "ok",
      "path": "a/ok.milk",
      "tier": "tv-safe",
      "load_ms": 12.000,
      "avg_render_ms": 4.000,
      "mean_luminance": 0.300000,
      "avg_motion": 0.050000,
      "reason": ""
    },
    {
      "id": "b/\"bad\"",
      "name": "\"bad\"",
      "path": "b/\"bad\".milk",
      "tier": "blocked",
      "load_ms": 0.000,
      "avg_render_ms": 0.000,
      "mean_luminance": 0.000000,
      "avg_motion": 0.000000,
      "reason": "load failed"
    }
  ]
}
)");
}

} // namespace
} // namespace spectrae::tools::triage
