#include "adapters/preset_manifest/preset_manifest_repository.hpp"
#include "core/preset_catalog.hpp"
#include "tools/triage/triage.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

namespace spectrae::tools::triage {
namespace {

// A simple preset that rendered fine.
PresetMetrics healthy() {
  PresetMetrics m;
  m.loaded = true;
  m.frames = 30;
  m.mean_luminance = 0.3;
  m.avg_motion = 0.05;
  m.complexity = 40;
  return m;
}

TEST_CASE("Triage names tiers as the manifest spells them", "[triage]") {
  CHECK(tier_name(Tier::TvSafe) == "tv-safe");
  CHECK(tier_name(Tier::DesktopOnly) == "desktop-only");
  CHECK(tier_name(Tier::Blocked) == "blocked");
}

TEST_CASE("Triage splits healthy presets by static complexity", "[triage]") {
  Thresholds t;
  t.tv_max_complexity = 100;
  PresetMetrics m = healthy();

  m.complexity = 100;
  Classification c = classify(m, t);
  CHECK(c.tier == Tier::TvSafe);
  CHECK(c.reason.empty());

  m.complexity = 101;
  c = classify(m, t);
  CHECK(c.tier == Tier::DesktopOnly);
  CHECK(c.reason.empty());

  // No complexity is too high to play on desktop: only broken output blocks a preset.
  m.complexity = std::numeric_limits<std::uint32_t>::max();
  CHECK(classify(m, t).tier == Tier::DesktopOnly);
}

TEST_CASE("Triage scores presets from their text alone", "[triage]") {
  SECTION("a preset with no custom code scores 0") {
    const Complexity c = preset_complexity("[preset00]\nfDecay=0.9\nzoom=1.0\n");
    CHECK(c.score == 0);
  }

  SECTION("every feature counts with its weight") {
    const std::string milk = "[preset00]\r\n"
                             "PER_PIXEL_1=zoom = zoom + 0.1*rad;\r\n"
                             "per_pixel_2=\r\n"
                             "per_pixel_3=rot = 0;\r\n"
                             "wavecode_0_enabled=1\n"
                             "wave_0_per_point1=x = sample;\n"
                             "wave_0_per_point2=y = 0.5;\n"
                             "wavecode_1_enabled=0\n"
                             "wave_1_per_point1=ignored = 1;\n"
                             "shapecode_0_enabled=1\n"
                             "shapecode_0_num_inst=4\n"
                             "shapecode_1_enabled=1\n"
                             "shapecode_2_enabled=1.000\n"
                             "shapecode_2_num_inst=5000\n"
                             "shapecode_3_num_inst=8\n"
                             "warp_1=`shader_body {\n"
                             "warp_2=`  ret = tex2D(sampler_main, uv).xyz;\n"
                             "warp_3=`\n"
                             "comp_1=`shader_body {\n"
                             "comp_2=`  ret = GetBlur2(uv) + tex2D(sampler_blur1, uv).xyz;\n"
                             "comp_3=`}\n"
                             "per_frame_1=wave_a = 0;\n"
                             "no equals sign here\n";
    const Complexity c = preset_complexity(milk);
    CHECK(c.per_pixel_lines == 2);
    CHECK(c.custom_waves == 1);
    CHECK(c.wave_point_lines == 2);
    CHECK(c.shape_instances == 4 + 1 + 1024);
    CHECK(c.warp_shader_lines == 2);
    CHECK(c.comp_shader_lines == 3);
    CHECK(c.blur_level == 2);
    CHECK(c.score == (10 + 2) + (10 + 3) + 20 * 2 + 2 * 2 + 8 + 2 + 2 * (4 + 1 + 1024));
  }

  SECTION("the score is a pure function of the text") {
    const std::string milk = "comp_1=`ret = GetBlur3(uv);\nper_pixel_1=zoom=1;\n";
    CHECK(preset_complexity(milk).score == preset_complexity(milk).score);
    CHECK(preset_complexity(milk).blur_level == 3);
  }
}

TEST_CASE("Triage takes the median of frame times", "[triage]") {
  CHECK(median({}) == 0.0);
  CHECK(median({3.0}) == 3.0);
  CHECK(median({9.0, 1.0, 5.0}) == 5.0);
  CHECK(median({4.0, 1.0, 100.0, 2.0}) == 3.0);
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
  m.mean_luminance = std::numeric_limits<double>::quiet_NaN();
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
  ok.metrics.flashes_per_second = 2;
  ok.result = classify(ok.metrics, {});
  ok.timings = {12.0, 4.0};
  ManifestEntry bad = make_entry("b/\"bad\".milk");
  bad.metrics.loaded = false;
  bad.metrics.avg_motion = std::numeric_limits<double>::infinity();
  bad.timings.load_ms = std::numeric_limits<double>::infinity();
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
      "complexity_score": 40,
      "mean_luminance": 0.300000,
      "avg_motion": 0.050000,
      "flashes_per_second": 2,
      "reason": ""
    },
    {
      "id": "b/\"bad\"",
      "name": "\"bad\"",
      "path": "b/\"bad\".milk",
      "tier": "blocked",
      "complexity_score": 0,
      "mean_luminance": 0.000000,
      "avg_motion": 0.000000,
      "reason": "load failed"
    }
  ]
}
)");

  CHECK(format_timings_json(entries) == R"({
  "version": 1,
  "generated_by": "spectrae_triage",
  "advisory": "CPU milliseconds on this host; not used for tiering",
  "presets": [
    { "id": "a/ok", "load_ms": 12.000, "render_ms": 4.000 },
    { "id": "b/\"bad\"", "load_ms": 0.000, "render_ms": 0.000 }
  ]
}
)");
}

TEST_CASE("PresetManifestRepository reads what triage writes", "[triage][preset_manifest]") {
  const std::filesystem::path dir =
      std::filesystem::temp_directory_path() / "spectrae_triage_round_trip";
  std::filesystem::remove_all(dir);
  std::filesystem::create_directories(dir);
  const std::filesystem::path manifest = dir / "manifest.json";

  std::vector<ManifestEntry> entries;
  const Tier tiers[] = {Tier::TvSafe, Tier::DesktopOnly, Tier::Blocked};
  const char* paths[] = {"Pack/Caf\xc3\xa9 \"quoted\" \\ back.milk", "Pack/Sub/deep.MILK",
                         "tab\there.milk"};
  for (std::size_t i = 0; i < 3; ++i) {
    ManifestEntry e = make_entry(paths[i]);
    e.metrics = healthy();
    if (i == 1) {
      e.metrics.flashes_per_second = 7;
    }
    e.result = {tiers[i], tiers[i] == Tier::Blocked ? "frozen: \"no\" motion" : ""};
    entries.push_back(e);
  }
  {
    std::ofstream out(manifest, std::ios::binary);
    out << format_manifest_json(entries);
  }

  adapters::preset_manifest::PresetManifestRepository repo(manifest, {});
  const std::vector<core::PresetMetadata> presets = repo.list_presets();
  std::filesystem::remove_all(dir);

  const core::PresetTier core_tiers[] = {core::PresetTier::TvSafe, core::PresetTier::DesktopOnly,
                                         core::PresetTier::Blocked};
  REQUIRE(presets.size() == entries.size());
  for (std::size_t i = 0; i < entries.size(); ++i) {
    CHECK(presets[i].id == entries[i].id);
    CHECK(presets[i].name == entries[i].name);
    CHECK(presets[i].path == entries[i].path);
    CHECK(presets[i].tier == core_tiers[i]);
    CHECK(presets[i].flashes_per_second.has_value() == (i == 1));
    CHECK_FALSE(presets[i].favorite);
    CHECK_FALSE(presets[i].banned);
  }
}

} // namespace
} // namespace spectrae::tools::triage
