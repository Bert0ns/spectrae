#include "adapters/preset_manifest/preset_manifest_repository.hpp"
#include "app/session.hpp"
#include "contract/null_visualizer_engine.hpp"
#include "core/preset_catalog.hpp"
#include "ports/i_clock.hpp"
#include "ports/i_rng.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <vector>

namespace spectrae {
namespace {

using adapters::preset_manifest::PresetManifestRepository;

struct TempDir {
  std::filesystem::path path;

  TempDir() {
    static std::atomic<unsigned long long> counter{0};
    std::random_device rd;
    const auto base = std::filesystem::temp_directory_path();
    for (;;) {
      const auto candidate = base / ("spectrae_manifest_test_" + std::to_string(rd()) + "_" +
                                     std::to_string(counter.fetch_add(1)));
      if (std::filesystem::create_directory(candidate)) {
        path = candidate;
        break;
      }
    }
  }

  ~TempDir() {
    std::error_code ec;
    std::filesystem::remove_all(path, ec);
  }

  TempDir(const TempDir&) = delete;
  TempDir& operator=(const TempDir&) = delete;
};

void write_text_file(const std::filesystem::path& path, const std::string& content) {
  if (path.has_parent_path()) {
    std::filesystem::create_directories(path.parent_path());
  }
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  REQUIRE(out.is_open());
  out.write(content.data(), static_cast<std::streamsize>(content.size()));
  REQUIRE(out.good());
}

std::string read_text_file(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  REQUIRE(in.is_open());
  return std::string{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

TEST_CASE("PresetManifestRepository parses tiered manifest, extra fields, and escaped strings",
          "[adapters][preset_manifest]") {
  TempDir tmp;
  const std::filesystem::path manifest_path = tmp.path / "manifest.json";
  const std::filesystem::path prefs_path = tmp.path / "prefs.json";
  const std::filesystem::path preset_file = tmp.path / "presets" / "solar.milk";

  write_text_file(preset_file, "[preset00]\nfRating=4.0\n");

  const std::string manifest_json = R"({
  "version": 1,
  "generated_by": "triage",
  "stats": {"total": 3, "flags": [true, false, null, -1.25e2]},
  "presets": [
    {
      "id": "solar_flare",
      "name": "Solar \"Flare\" \\ Caf\u00e9",
      "path": "presets/solar.milk",
      "tier": "tv-safe",
      "render_ms": 2.4,
      "notes": {"shader": "ok", "tags": ["bright", "fast"]}
    },
    {
      "id": "heavy_tunnel",
      "name": "Heavy Tunnel",
      "path": "presets/tunnel.milk",
      "tier": "desktop-only"
    },
    {
      "id": "broken_shader",
      "name": "Broken Shader",
      "path": "presets/broken.milk",
      "tier": "blocked"
    }
  ]
})";
  write_text_file(manifest_path, manifest_json);

  PresetManifestRepository repo(manifest_path, prefs_path);
  const std::vector<core::PresetMetadata> presets = repo.list_presets();

  REQUIRE(presets.size() == 3U);

  CHECK(presets[0].id == "solar_flare");
  CHECK(presets[0].name == "Solar \"Flare\" \\ Caf\xC3\xA9");
  CHECK(presets[0].path == "presets/solar.milk");
  CHECK(presets[0].tier == core::PresetTier::TvSafe);
  CHECK_FALSE(presets[0].favorite);
  CHECK_FALSE(presets[0].banned);

  CHECK(presets[1].id == "heavy_tunnel");
  CHECK(presets[1].tier == core::PresetTier::DesktopOnly);

  CHECK(presets[2].id == "broken_shader");
  CHECK(presets[2].tier == core::PresetTier::Blocked);

  const auto text = repo.read_preset_text("solar_flare");
  REQUIRE(text.has_value());
  CHECK(*text == "[preset00]\nfRating=4.0\n");
  CHECK_FALSE(repo.read_preset_text("heavy_tunnel").has_value());
  CHECK_FALSE(repo.read_preset_text("unknown_id").has_value());
}

TEST_CASE("PresetManifestRepository handles missing, corrupt, and malformed manifests",
          "[adapters][preset_manifest]") {
  TempDir tmp;
  const std::filesystem::path prefs_path = tmp.path / "prefs.json";

  SECTION("missing manifest returns empty list") {
    PresetManifestRepository repo(tmp.path / "does_not_exist.json", prefs_path);
    CHECK(repo.list_presets().empty());
    CHECK_FALSE(repo.read_preset_text("anything").has_value());
  }

  SECTION("corrupt JSON returns empty list") {
    const std::filesystem::path manifest_path = tmp.path / "corrupt.json";
    write_text_file(manifest_path, R"({"version": 1, "presets": [invalid)");
    PresetManifestRepository repo(manifest_path, prefs_path);
    CHECK(repo.list_presets().empty());
  }

  SECTION("unsupported version returns empty list") {
    const std::filesystem::path manifest_path = tmp.path / "v2.json";
    write_text_file(
        manifest_path,
        R"({"version": 2, "presets": [{"id": "a", "path": "a.milk", "tier": "tv-safe"}]})");
    PresetManifestRepository repo(manifest_path, prefs_path);
    CHECK(repo.list_presets().empty());
  }

  SECTION("malformed preset entries are skipped while valid entries load") {
    const std::filesystem::path manifest_path = tmp.path / "mixed.json";
    write_text_file(manifest_path, R"({
      "version": 1,
      "presets": [
        42,
        {"id": "", "name": "Empty id", "path": "a.milk", "tier": "tv-safe"},
        {"id": "missing_path", "name": "No path", "tier": "tv-safe"},
        {"id": "bad_tier", "name": "Bad tier", "path": "b.milk", "tier": "mobile-only"},
        {"id": "bad_name", "name": 123, "path": "c.milk", "tier": "tv-safe"},
        {"id": "valid_1", "path": "valid.milk", "tier": "tv-safe"},
        {"id": "valid_2", "name": "Valid Two", "path": "v2.milk", "tier": "desktop-only"}
      ]
    })");
    PresetManifestRepository repo(manifest_path, prefs_path);
    const std::vector<core::PresetMetadata> presets = repo.list_presets();
    REQUIRE(presets.size() == 2U);
    CHECK(presets[0].id == "valid_1");
    CHECK(presets[0].name == "valid_1");
    CHECK(presets[0].tier == core::PresetTier::TvSafe);
    CHECK(presets[1].id == "valid_2");
    CHECK(presets[1].name == "Valid Two");
    CHECK(presets[1].tier == core::PresetTier::DesktopOnly);
  }
}

TEST_CASE("PresetManifestRepository persists preferences separately and handles errors",
          "[adapters][preset_manifest]") {
  TempDir tmp;
  const std::filesystem::path manifest_path = tmp.path / "manifest.json";
  const std::filesystem::path prefs_path = tmp.path / "nested" / "user" / "preferences.json";

  const std::string original_manifest = R"({
  "version": 1,
  "presets": [
    {"id": "p1", "name": "One", "path": "p1.milk", "tier": "tv-safe"},
    {"id": "p\"2", "name": "Two", "path": "p2.milk", "tier": "desktop-only"}
  ]
})";
  write_text_file(manifest_path, original_manifest);

  PresetManifestRepository repo(manifest_path, prefs_path);
  CHECK_FALSE(repo.save_preference("", true, false));

  REQUIRE(repo.save_preference("p1", true, false));
  REQUIRE(repo.save_preference("p\"2", false, true));

  // Manifest file must never be altered by save_preference.
  CHECK(read_text_file(manifest_path) == original_manifest);

  // Reload in a fresh repository instance and verify overlay.
  PresetManifestRepository reloaded(manifest_path, prefs_path);
  const std::vector<core::PresetMetadata> presets = reloaded.list_presets();
  REQUIRE(presets.size() == 2U);
  CHECK(presets[0].id == "p1");
  CHECK(presets[0].favorite);
  CHECK_FALSE(presets[0].banned);
  CHECK(presets[1].id == "p\"2");
  CHECK_FALSE(presets[1].favorite);
  CHECK(presets[1].banned);

  // Update p1 without losing p"2.
  REQUIRE(reloaded.save_preference("p1", false, true));
  const std::vector<core::PresetMetadata> updated = reloaded.list_presets();
  REQUIRE(updated.size() == 2U);
  CHECK_FALSE(updated[0].favorite);
  CHECK(updated[0].banned);
  CHECK_FALSE(updated[1].favorite);
  CHECK(updated[1].banned);

  // Corrupt preferences file does not break manifest loading.
  write_text_file(prefs_path, "{not valid json");
  const std::vector<core::PresetMetadata> fallback = reloaded.list_presets();
  REQUIRE(fallback.size() == 2U);
  CHECK_FALSE(fallback[0].favorite);
  CHECK_FALSE(fallback[0].banned);

  // Unwritable preferences path (directory path) returns false.
  PresetManifestRepository bad_prefs_repo(manifest_path, tmp.path);
  CHECK_FALSE(bad_prefs_repo.save_preference("p1", true, false));
}

TEST_CASE("PresetManifestRepository integrates with app::Director and core::PresetCatalog",
          "[adapters][preset_manifest][app][director]") {
  TempDir tmp;
  const std::filesystem::path manifest_path = tmp.path / "manifest.json";
  const std::filesystem::path prefs_path = tmp.path / "prefs.json";

  write_text_file(manifest_path, R"({
  "version": 1,
  "presets": [
    {"id": "tv_a", "name": "TV A", "path": "tv_a.milk", "tier": "tv-safe"},
    {"id": "tv_b", "name": "TV B", "path": "tv_b.milk", "tier": "tv-safe"},
    {"id": "desk_only", "name": "Desktop", "path": "desk.milk", "tier": "desktop-only"},
    {"id": "blocked_x", "name": "Blocked", "path": "blocked.milk", "tier": "blocked"}
  ]
})");

  PresetManifestRepository repo(manifest_path, prefs_path);
  contract::NullVisualizerEngine engine;
  ports::DeterministicRng rng(42);
  app::DirectorConfig cfg;
  cfg.scheduler.max_tier = core::PresetTier::TvSafe;

  ports::FixedClock clock(1.0);
  app::Session session(clock, nullptr, &engine, &repo, nullptr, &rng, cfg);
  app::Director& director = session.director();
  REQUIRE(director.catalog().size() == 4U);
  REQUIRE(director.catalog().eligible_for_tier(core::PresetTier::TvSafe).size() == 2U);

  director.step({0.0, 1.0 / 60.0, 1U}, {0U, 1280U, 720U});
  const core::PresetMetadata* active = director.current_preset();
  REQUIRE(active != nullptr);
  const std::string first_id = active->id;
  CHECK((first_id == "tv_a" || first_id == "tv_b"));

  REQUIRE(session.library().toggle_favorite());
  REQUIRE(session.library().ban_current());
  REQUIRE(director.current_preset() != nullptr);
  const std::string second_id = director.current_preset()->id;
  CHECK(second_id != first_id);

  // Reload into a new repository + Director: banned preset stays ineligible.
  PresetManifestRepository repo_reloaded(manifest_path, prefs_path);
  ports::DeterministicRng rng2(42);
  app::Session session2(clock, nullptr, &engine, &repo_reloaded, nullptr, &rng2, cfg);
  app::Director& director2 = session2.director();
  const core::PresetMetadata* banned_meta = director2.catalog().find(first_id);
  REQUIRE(banned_meta != nullptr);
  CHECK(banned_meta->favorite);
  CHECK(banned_meta->banned);

  const auto eligible = director2.catalog().eligible_for_tier(core::PresetTier::TvSafe);
  REQUIRE(eligible.size() == 1U);
  CHECK(eligible[0]->id == second_id);
}

TEST_CASE("PresetManifestRepository rejects traversal and non-regular preset paths",
          "[adapters][preset_manifest]") {
  TempDir tmp;
  const std::filesystem::path bundle_dir = tmp.path / "bundle";
  const std::filesystem::path manifest_path = bundle_dir / "manifest.json";
  const std::filesystem::path prefs_path = bundle_dir / "prefs.json";
  const std::filesystem::path outside_file = tmp.path / "secret.milk";
  const std::filesystem::path inside_file = bundle_dir / "presets" / "ok.milk";
  const std::filesystem::path dir_target = bundle_dir / "presets";

  write_text_file(outside_file, "secret=1\n");
  write_text_file(inside_file, "ok=1\n");

  const std::string manifest_json =
      std::string("{\n  \"version\": 1,\n  \"presets\": [\n") +
      R"(    {"id": "parent_rel", "path": "../secret.milk", "tier": "tv-safe"},)" + "\n" +
      R"(    {"id": "nested_rel", "path": "presets/../../secret.milk", "tier": "tv-safe"},)" +
      "\n" + "    {\"id\": \"abs_path\", \"path\": \"" + outside_file.generic_string() +
      "\", \"tier\": \"tv-safe\"},\n" +
      R"(    {"id": "dir_path", "path": "presets", "tier": "tv-safe"},)" + "\n" +
      R"(    {"id": "safe_ok", "path": "presets/ok.milk", "tier": "tv-safe"})" + "\n  ]\n}\n";
  write_text_file(manifest_path, manifest_json);

  REQUIRE(std::filesystem::is_directory(dir_target));

  PresetManifestRepository repo(manifest_path, prefs_path);
  CHECK_FALSE(repo.read_preset_text("parent_rel").has_value());
  CHECK_FALSE(repo.read_preset_text("nested_rel").has_value());
  CHECK_FALSE(repo.read_preset_text("abs_path").has_value());
  CHECK_FALSE(repo.read_preset_text("dir_path").has_value());

  const auto ok_text = repo.read_preset_text("safe_ok");
  REQUIRE(ok_text.has_value());
  CHECK(*ok_text == "ok=1\n");
}

TEST_CASE("PresetManifestRepository strips optional UTF-8 BOM from manifest and preferences",
          "[adapters][preset_manifest]") {
  TempDir tmp;
  const std::filesystem::path manifest_path = tmp.path / "manifest.json";
  const std::filesystem::path prefs_path = tmp.path / "prefs.json";
  const std::string bom = "\xEF\xBB\xBF";

  write_text_file(manifest_path, bom + R"({
  "version": 1,
  "presets": [
    {"id": "bom_preset", "name": "BOM Preset", "path": "bom.milk", "tier": "tv-safe"}
  ]
})");
  write_text_file(prefs_path, bom + R"({
  "preferences": {
    "bom_preset": {"favorite": true, "banned": false}
  }
})");

  PresetManifestRepository repo(manifest_path, prefs_path);
  const std::vector<core::PresetMetadata> presets = repo.list_presets();
  REQUIRE(presets.size() == 1U);
  CHECK(presets[0].id == "bom_preset");
  CHECK(presets[0].favorite);
  CHECK_FALSE(presets[0].banned);
}

TEST_CASE("PresetManifestRepository reads author, motion, and thumbnail when present",
          "[adapters][preset_manifest]") {
  TempDir tmp;
  const std::filesystem::path manifest_path = tmp.path / "manifest.json";
  write_text_file(manifest_path, R"json({
  "version": 1,
  "presets": [
    {"id": "a", "name": "$$$ Royal - Mashup_(13)", "path": "a.milk", "tier": "tv-safe",
     "avg_motion": 0.009082, "flashes_per_second": 4, "thumbnail": "thumbs/a.webp"},
    {"id": "b", "name": "Geiss - Molten Glass", "author": "Ryan Geiss", "path": "b.milk",
     "tier": "tv-safe"},
    {"id": "c", "name": "Geiss - Wrong Types", "author": 5, "path": "c.milk", "tier": "tv-safe",
     "avg_motion": "fast", "flashes_per_second": "no", "thumbnail": false},
    {"id": "dir/Some - id_only", "path": "d.milk", "tier": "tv-safe", "author": ""}
  ]
})json");

  PresetManifestRepository repo(manifest_path, {});
  const std::vector<core::PresetMetadata> presets = repo.list_presets();
  REQUIRE(presets.size() == 4U);

  CHECK(presets[0].author == "Royal");
  CHECK(presets[0].name == "Mashup (13)");
  CHECK(presets[0].avg_motion == 0.009082F);
  CHECK(presets[0].flashes_per_second == 4.0F);
  CHECK(presets[0].thumbnail == "thumbs/a.webp");

  CHECK(presets[1].author == "Ryan Geiss");
  CHECK(presets[1].name == "Molten Glass");
  CHECK_FALSE(presets[1].avg_motion.has_value());
  CHECK_FALSE(presets[1].flashes_per_second.has_value());
  CHECK(presets[1].thumbnail.empty());

  CHECK(presets[2].author == "Geiss");
  CHECK(presets[2].name == "Wrong Types");
  CHECK_FALSE(presets[2].avg_motion.has_value());
  CHECK_FALSE(presets[2].flashes_per_second.has_value());
  CHECK(presets[2].thumbnail.empty());

  // Without a name the id is shown as it is.
  CHECK(presets[3].author.empty());
  CHECK(presets[3].name == "dir/Some - id_only");
}

TEST_CASE("The bundled pack fills every mood", "[adapters][preset_manifest]") {
  PresetManifestRepository repo(SPECTRAE_PACK_MANIFEST, {});
  const std::vector<core::PresetMetadata> presets = repo.list_presets();
  // Floors, not exact counts, so that excluding a preset (ADR-0007) needs no edit here.
  REQUIRE(presets.size() >= 440U);
  const auto count = [&presets](core::Mood mood) {
    return std::count_if(
        presets.begin(), presets.end(),
        [mood](const core::PresetMetadata& preset) { return core::mood_of(preset) == mood; });
  };
  CHECK(count(core::Mood::Calm) >= 220);
  CHECK(count(core::Mood::Flow) >= 130);
  CHECK(count(core::Mood::Wild) >= 60);
}

TEST_CASE("The bundled pack has Spectrae's own visuals", "[adapters][preset_manifest]") {
  PresetManifestRepository repo(SPECTRAE_PACK_MANIFEST, {});
  std::vector<std::string> own;
  for (const core::PresetMetadata& preset : repo.list_presets()) {
    if (preset.author == "Spectrae") {
      own.push_back(preset.name);
      CHECK_FALSE(core::is_flashing(preset));
      CHECK_FALSE(preset.thumbnail.empty());
    }
  }
  CHECK(own == std::vector<std::string>{"Event Horizon", "Lotus", "Northern Lake", "Silk Threads"});
}

TEST_CASE("Skipping flashing presets leaves every mood of the bundled pack with some",
          "[adapters][preset_manifest][flashing]") {
  PresetManifestRepository repo(SPECTRAE_PACK_MANIFEST, {});
  const std::vector<core::PresetMetadata> presets = repo.list_presets();
  const auto steady = [&presets](core::Mood mood) {
    return std::count_if(presets.begin(), presets.end(), [mood](const core::PresetMetadata& p) {
      return p.flashes_per_second.has_value() && core::mood_of(p) == mood && !core::is_flashing(p);
    });
  };
  CHECK(steady(core::Mood::Calm) >= 220);
  CHECK(steady(core::Mood::Flow) >= 115);
  CHECK(steady(core::Mood::Wild) >= 45);
}

TEST_CASE("Likes and lifted bans survive a restart", "[adapters][preset_manifest][app]") {
  TempDir tmp;
  const std::filesystem::path prefs_path = tmp.path / "prefs.json";
  ports::FixedClock clock(1.0);
  contract::NullVisualizerEngine engine;
  std::string hidden;
  std::string liked;
  {
    PresetManifestRepository repo(SPECTRAE_PACK_MANIFEST, prefs_path);
    app::Session session(clock, nullptr, &engine, &repo);
    app::Director& director = session.director();
    director.step({0.0, 1.0 / 60.0, 0U}, {0U, 640U, 360U});
    hidden = director.current_preset()->id;
    REQUIRE(session.library().ban_current());
    liked = director.current_preset()->id;
    REQUIRE(session.library().set_favorite(liked, true));
  }
  {
    PresetManifestRepository repo(SPECTRAE_PACK_MANIFEST, prefs_path);
    app::Session session(clock, nullptr, &engine, &repo);
    app::Director& director = session.director();
    CHECK(session.library().hidden_count() == 1U);
    CHECK(director.catalog().find(hidden)->banned);
    CHECK(director.set_pool(core::PlaybackPool::Liked));
    REQUIRE(session.library().unhide_all());
  }
  PresetManifestRepository repo(SPECTRAE_PACK_MANIFEST, prefs_path);
  const app::Session session(clock, nullptr, &engine, &repo);
  CHECK(session.library().hidden_count() == 0U);
  CHECK(session.library().catalog().find(liked)->favorite);
}

TEST_CASE("Damaged preferences are preserved and can be saved again",
          "[adapters][preset_manifest]") {
  for (const std::string& damaged :
       {std::string("{broken"), std::string("[]"), std::string(R"({"preferences":[]})")}) {
    TempDir tmp;
    const auto manifest = tmp.path / "manifest.json";
    const auto prefs = tmp.path / "preferences.json";
    write_text_file(
        manifest,
        R"({"presets":[{"id":"liked","name":"Liked","path":"a.milk","tier":"tv-safe"},{"id":"hidden","name":"Hidden","path":"b.milk","tier":"tv-safe"}]})");
    write_text_file(prefs, damaged);
    PresetManifestRepository repo(manifest, prefs);
    REQUIRE(repo.save_preference("liked", true, false));
    REQUIRE(repo.save_preference("hidden", false, true));
    CHECK(read_text_file(tmp.path / "preferences.json.bad") == damaged);
    const auto presets = repo.list_presets();
    REQUIRE(presets.size() == 2);
    CHECK(presets[0].favorite);
    CHECK(presets[1].banned);
  }
}

TEST_CASE("Blank preferences preserve an existing backup", "[adapters][preset_manifest]") {
  for (const std::string& blank :
       {std::string(), std::string(" \t\n"), std::string("\xef\xbb\xbf \n")}) {
    TempDir tmp;
    const auto prefs = tmp.path / "preferences.json";
    const auto backup = tmp.path / "preferences.json.bad";
    write_text_file(prefs, blank);
    write_text_file(backup, "previous backup");
    PresetManifestRepository repo({}, prefs);
    REQUIRE(repo.save_preference("liked", true, false));
    CHECK(read_text_file(backup) == "previous backup");
  }
}

TEST_CASE("Preferences are left alone when the backup cannot be created",
          "[adapters][preset_manifest]") {
  TempDir tmp;
  const auto prefs = tmp.path / "preferences.json";
  write_text_file(prefs, "{broken");
  std::filesystem::create_directory(tmp.path / "preferences.json.bad");
  PresetManifestRepository repo({}, prefs);
  CHECK_FALSE(repo.save_preference("liked", true, false));
  CHECK(read_text_file(prefs) == "{broken");
}

TEST_CASE("A preferences batch keeps unrelated entries", "[adapters][preset_manifest]") {
  TempDir tmp;
  const auto manifest = tmp.path / "manifest.json";
  const auto prefs = tmp.path / "preferences.json";
  write_text_file(manifest, R"({"presets":[
    {"id":"a","name":"A","path":"a.milk","tier":"tv-safe"},
    {"id":"b","name":"B","path":"b.milk","tier":"tv-safe"},
    {"id":"c","name":"C","path":"c.milk","tier":"tv-safe"}]})");
  PresetManifestRepository repo(manifest, prefs);
  REQUIRE(repo.save_preference("c", true, false));
  auto batch = repo.list_presets();
  batch[0].banned = true;
  batch[1].banned = true;
  REQUIRE(repo.save_preferences({batch.data(), 2}));
  const auto saved = repo.list_presets();
  REQUIRE(saved.size() == 3);
  CHECK(saved[0].banned);
  CHECK(saved[1].banned);
  CHECK(saved[2].favorite);
}

#ifndef _WIN32
TEST_CASE("Unreadable preferences are left alone", "[adapters][preset_manifest]") {
  TempDir tmp;
  const auto prefs = tmp.path / "preferences.json";
  write_text_file(prefs, "{broken");
  std::filesystem::permissions(prefs, std::filesystem::perms::none);
  std::ifstream probe(prefs);
  if (!probe) {
    PresetManifestRepository repo({}, prefs);
    CHECK_FALSE(repo.save_preference("liked", true, false));
    CHECK_FALSE(std::filesystem::exists(tmp.path / "preferences.json.bad"));
  }
  std::filesystem::permissions(prefs, std::filesystem::perms::owner_read |
                                          std::filesystem::perms::owner_write);
  CHECK(read_text_file(prefs) == "{broken");
}
#endif

} // namespace
} // namespace spectrae
