#include "adapters/preset_manifest/preset_manifest_repository.hpp"
#include "hosts/android/pack_extractor.hpp"
#include "hosts/desktop/host_support.hpp"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace {

namespace fs = std::filesystem;
using spectrae::hosts::android::extract_preset_pack;
using spectrae::hosts::android::PackExtractResult;

struct TempDir {
  fs::path path;
  explicit TempDir(std::string_view tag) {
    static std::atomic<int> counter{0};
    path = fs::temp_directory_path() /
           ("spectrae_pack_test_" + std::string(tag) + "_" + std::to_string(++counter));
    std::error_code ec;
    fs::remove_all(path, ec);
    fs::create_directories(path);
  }
  ~TempDir() {
    std::error_code ec;
    fs::remove_all(path, ec);
  }
};

std::string sample_manifest(std::string_view preset_file) {
  return std::string("{\n"
                     "  \"version\": 1,\n"
                     "  \"generated_by\": \"spectrae_pack\",\n"
                     "  \"counts\": { \"tv_safe\": 1, \"desktop_only\": 0, \"blocked\": 0 },\n"
                     "  \"presets\": [\n"
                     "    {\n"
                     "      \"id\": \"presets/sample\",\n"
                     "      \"name\": \"Sample Preset\",\n"
                     "      \"path\": \"") +
         std::string(preset_file) +
         "\",\n"
         "      \"tier\": \"tv-safe\",\n"
         "      \"complexity_score\": 10,\n"
         "      \"mean_luminance\": 0.25,\n"
         "      \"avg_motion\": 0.05,\n"
         "      \"reason\": \"\"\n"
         "    }\n"
         "  ]\n"
         "}\n";
}

} // namespace

TEST_CASE("preset pack extracts once and skips re-extraction when version matches", "[android]") {
  TempDir tmp("idempotent");
  std::map<std::string, std::string> assets{
      {"presets/pack_version.txt", "v1-aaaa1111bbbb2222\n"},
      {"presets/pack_files.txt", "manifest.json\npresets/01_alpha.milk\ntextures/clouds.jpg\n"},
      {"presets/manifest.json", sample_manifest("presets/01_alpha.milk")},
      {"presets/presets/01_alpha.milk", "[preset00]\nfDecay=0.98\n"},
      {"presets/textures/clouds.jpg", "JPGDATA"},
  };

  std::size_t reads = 0;
  auto reader = [&](std::string_view key) -> std::optional<std::string> {
    ++reads;
    const auto it = assets.find(std::string(key));
    return it != assets.end() ? std::optional<std::string>(it->second) : std::nullopt;
  };

  const PackExtractResult first = extract_preset_pack(tmp.path, "presets", reader);
  REQUIRE(first.ok);
  CHECK(first.extracted);
  CHECK(first.version == "v1-aaaa1111bbbb2222");
  CHECK(first.files_written == 3U);
  CHECK(fs::is_regular_file(first.manifest_path));
  CHECK(fs::is_regular_file(first.pack_dir / "presets/01_alpha.milk"));
  CHECK(fs::is_regular_file(first.textures_dir / "clouds.jpg"));
  CHECK(reads == 5U); // version + file list + 3 files.

  // Verify the extracted pack loads through PresetManifestRepository + PathResolvingRepository.
  spectrae::hosts::desktop::PathResolvingRepository repo(
      std::make_unique<spectrae::adapters::preset_manifest::PresetManifestRepository>(
          first.manifest_path, tmp.path / "preferences.json"),
      first.pack_dir);
  const auto presets = repo.list_presets();
  REQUIRE(presets.size() == 1U);
  CHECK(fs::is_regular_file(presets.front().path));

  // Second launch: validates version + pack_files.txt and skips reading/writing payloads.
  reads = 0;
  const PackExtractResult second = extract_preset_pack(tmp.path, "presets", reader);
  REQUIRE(second.ok);
  CHECK_FALSE(second.extracted);
  CHECK(second.files_written == 0U);
  CHECK(second.manifest_path == first.manifest_path);
  CHECK(second.textures_dir == first.textures_dir);
  CHECK(reads == 2U); // pack_version.txt + pack_files.txt only.
}

TEST_CASE("preset pack version bump re-extracts and cleans up stale files", "[android]") {
  TempDir tmp("upgrade");
  std::map<std::string, std::string> assets{
      {"presets/pack_version.txt", "v1-old\n"},
      {"presets/pack_files.txt", "manifest.json\npresets/old.milk\ntextures/stale.jpg\n"},
      {"presets/manifest.json", sample_manifest("presets/old.milk")},
      {"presets/presets/old.milk", "[preset00]\n"},
      {"presets/textures/stale.jpg", "OLD"},
  };
  auto reader = [&](std::string_view key) -> std::optional<std::string> {
    const auto it = assets.find(std::string(key));
    return it != assets.end() ? std::optional<std::string>(it->second) : std::nullopt;
  };

  const PackExtractResult v1 = extract_preset_pack(tmp.path, "presets", reader);
  REQUIRE(v1.ok);
  REQUIRE(fs::is_regular_file(v1.pack_dir / "presets/old.milk"));
  REQUIRE(fs::is_regular_file(v1.pack_dir / "textures/stale.jpg"));

  // Upgrade to v2 with different files and no textures directory.
  assets = {
      {"presets/pack_version.txt", "v1-new\n"},
      {"presets/pack_files.txt", "manifest.json\npresets/new.milk\n"},
      {"presets/manifest.json", sample_manifest("presets/new.milk")},
      {"presets/presets/new.milk", "[preset00]\nfDecay=0.95\n"},
  };

  const PackExtractResult v2 = extract_preset_pack(tmp.path, "presets", reader);
  REQUIRE(v2.ok);
  CHECK(v2.extracted);
  CHECK(v2.version == "v1-new");
  CHECK(v2.files_written == 2U);
  CHECK(fs::is_regular_file(v2.pack_dir / "presets/new.milk"));
  CHECK_FALSE(fs::exists(v2.pack_dir / "presets/old.milk"));
  CHECK_FALSE(fs::exists(v2.pack_dir / "textures/stale.jpg"));
  CHECK(v2.textures_dir.empty());
}

TEST_CASE("preset pack rejects unsafe paths and preserves existing cache on error", "[android]") {
  TempDir tmp("unsafe");
  std::map<std::string, std::string> assets{
      {"presets/pack_version.txt", "v1-good\n"},
      {"presets/pack_files.txt", "manifest.json\npresets/a.milk\n"},
      {"presets/manifest.json", sample_manifest("presets/a.milk")},
      {"presets/presets/a.milk", "[preset00]\n"},
  };
  auto reader = [&](std::string_view key) -> std::optional<std::string> {
    const auto it = assets.find(std::string(key));
    return it != assets.end() ? std::optional<std::string>(it->second) : std::nullopt;
  };

  REQUIRE(extract_preset_pack(tmp.path, "presets", reader).ok);

  // Path traversal in an update fails without touching the existing pack.
  assets["presets/pack_version.txt"] = "v1-bad\n";
  assets["presets/pack_files.txt"] = "manifest.json\n../escape.milk\n";
  const PackExtractResult bad = extract_preset_pack(tmp.path, "presets", reader);
  CHECK_FALSE(bad.ok);
  CHECK(fs::is_regular_file(tmp.path / "preset_pack/presets/a.milk"));
  CHECK_FALSE(fs::exists(tmp.path / "escape.milk"));

  // Missing manifest.json forces re-extraction even when stamp matches.
  fs::remove(tmp.path / "preset_pack/manifest.json");
  assets["presets/pack_version.txt"] = "v1-good\n";
  assets["presets/pack_files.txt"] = "manifest.json\npresets/a.milk\n";
  const PackExtractResult repaired = extract_preset_pack(tmp.path, "presets", reader);
  REQUIRE(repaired.ok);
  CHECK(repaired.extracted);
  CHECK(fs::is_regular_file(repaired.manifest_path));
}

TEST_CASE("preset pack re-extracts when a cached .milk file is deleted or empty", "[android]") {
  TempDir tmp("partial_cache");
  std::map<std::string, std::string> assets{
      {"presets/pack_version.txt", "v1-complete\n"},
      {"presets/pack_files.txt", "manifest.json\npresets/alpha.milk\ntextures/clouds.jpg\n"},
      {"presets/manifest.json", sample_manifest("presets/alpha.milk")},
      {"presets/presets/alpha.milk", "[preset00]\nfDecay=0.98\n"},
      {"presets/textures/clouds.jpg", "JPGDATA"},
  };
  auto reader = [&](std::string_view key) -> std::optional<std::string> {
    const auto it = assets.find(std::string(key));
    return it != assets.end() ? std::optional<std::string>(it->second) : std::nullopt;
  };

  const PackExtractResult initial = extract_preset_pack(tmp.path, "presets", reader);
  REQUIRE(initial.ok);
  const fs::path milk_path = initial.pack_dir / "presets/alpha.milk";
  REQUIRE(fs::is_regular_file(milk_path));

  // Delete one .milk file while .pack_version and manifest.json remain intact.
  fs::remove(milk_path);
  REQUIRE_FALSE(fs::exists(milk_path));
  REQUIRE(fs::is_regular_file(initial.manifest_path));
  REQUIRE(fs::is_regular_file(initial.pack_dir / ".pack_version"));

  const PackExtractResult restored = extract_preset_pack(tmp.path, "presets", reader);
  REQUIRE(restored.ok);
  CHECK(restored.extracted);
  CHECK(restored.files_written == 3U);
  CHECK(fs::is_regular_file(milk_path));
  CHECK(fs::file_size(milk_path) == assets["presets/presets/alpha.milk"].size());

  // Truncating a cached .milk file to 0 bytes also triggers re-extraction.
  {
    std::ofstream truncate(milk_path, std::ios::binary | std::ios::trunc);
    REQUIRE(truncate.good());
  }
  REQUIRE(fs::file_size(milk_path) == 0U);

  const PackExtractResult repaired = extract_preset_pack(tmp.path, "presets", reader);
  REQUIRE(repaired.ok);
  CHECK(repaired.extracted);
  CHECK(fs::file_size(milk_path) == assets["presets/presets/alpha.milk"].size());
}
