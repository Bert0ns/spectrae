#include "adapters/preset_manifest/combined_preset_repository.hpp"
#include "adapters/preset_manifest/preset_import_export.hpp"
#include "adapters/preset_manifest/preset_manifest_repository.hpp"
#include "app/director.hpp"
#include "core/preset_catalog.hpp"
#include "hosts/desktop/desktop_cli.hpp"
#include "hosts/desktop/desktop_controller.hpp"
#include "hosts/desktop/host_support.hpp"
#include "hosts/desktop/transfer_message.hpp"
#include "ports/i_visualizer_engine.hpp"

#include <catch2/catch_test_macros.hpp>
#include <miniz.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <future>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

#if !defined(_WIN32)
#include <fcntl.h>
#endif

namespace {

namespace fs = std::filesystem;
using namespace spectrae;
using namespace spectrae::adapters::preset_manifest;

struct TempDir {
  fs::path path;

  TempDir() {
    static std::atomic<std::uint64_t> counter{0};
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    path = fs::temp_directory_path() /
           ("spectrae_import_test_" + std::to_string(stamp) + "_" + std::to_string(++counter));
    fs::create_directories(path);
  }

  ~TempDir() {
    std::error_code ec;
    fs::remove_all(path, ec);
  }
};

void write_bytes(const fs::path& p, std::string_view data) {
  fs::create_directories(p.parent_path());
  std::ofstream out(p, std::ios::binary | std::ios::trunc);
  REQUIRE(static_cast<bool>(out));
  out.write(data.data(), static_cast<std::streamsize>(data.size()));
  REQUIRE(static_cast<bool>(out));
}

std::vector<std::uint8_t> make_zip(const std::vector<std::pair<std::string, std::string>>& files) {
  mz_zip_archive zip{};
  REQUIRE(mz_zip_writer_init_heap(&zip, 0, 16384));
  for (const auto& [name, content] : files) {
    REQUIRE(mz_zip_writer_add_mem(&zip, name.c_str(), content.data(), content.size(),
                                  MZ_DEFAULT_LEVEL));
  }
  void* buf = nullptr;
  std::size_t size = 0;
  REQUIRE(mz_zip_writer_finalize_heap_archive(&zip, &buf, &size));
  std::vector<std::uint8_t> out(static_cast<const std::uint8_t*>(buf),
                                static_cast<const std::uint8_t*>(buf) + size);
  mz_free(buf);
  mz_zip_writer_end(&zip);
  return out;
}

// Replaces all occurrences of `from` with equal-length `to` in raw ZIP bytes so tests can craft
// hostile paths (like "../") that miniz's writer itself refuses to emit.
void patch_zip_bytes(std::vector<std::uint8_t>& zip_bytes, std::string_view from,
                     std::string_view to) {
  REQUIRE(from.size() == to.size());
  std::size_t hits = 0;
  for (std::size_t i = 0; i + from.size() <= zip_bytes.size(); ++i) {
    if (std::string_view(reinterpret_cast<const char*>(zip_bytes.data() + i), from.size()) ==
        from) {
      for (std::size_t j = 0; j < to.size(); ++j) {
        zip_bytes[i + j] = static_cast<std::uint8_t>(to[j]);
      }
      ++hits;
    }
  }
  REQUIRE(hits >= 2U); // Local file header + central directory header.
}

// Patches the first Central Directory entry's external_attr to mark it as a Unix symlink (S_IFLNK).
void mark_first_entry_as_symlink(std::vector<std::uint8_t>& zip_bytes) {
  // Central Directory File Header signature: 0x02014b50 ("PK\x01\x02").
  for (std::size_t i = 0; i + 46 <= zip_bytes.size(); ++i) {
    if (zip_bytes[i] == 0x50 && zip_bytes[i + 1] == 0x4b && zip_bytes[i + 2] == 0x01 &&
        zip_bytes[i + 3] == 0x02) {
      // version_made_by (offset 4): high byte = 3 (Unix).
      zip_bytes[i + 5] = 3;
      // external_attr (offset 38..41, little-endian): (0120777 << 16).
      const std::uint32_t ext_attr = (0120777U << 16U);
      zip_bytes[i + 38] = static_cast<std::uint8_t>(ext_attr & 0xFFU);
      zip_bytes[i + 39] = static_cast<std::uint8_t>((ext_attr >> 8U) & 0xFFU);
      zip_bytes[i + 40] = static_cast<std::uint8_t>((ext_attr >> 16U) & 0xFFU);
      zip_bytes[i + 41] = static_cast<std::uint8_t>((ext_attr >> 24U) & 0xFFU);
      return;
    }
  }
  FAIL("Central directory signature not found");
}

// Patches the first Local File Header and Central Directory Header to forge a small
// uncompressed size, testing that streaming extraction catches zip bombs with lying headers.
void forge_first_entry_uncomp_size(std::vector<std::uint8_t>& zip_bytes, std::uint32_t forged) {
  auto write_le32 = [&](std::size_t pos) {
    zip_bytes[pos] = static_cast<std::uint8_t>(forged & 0xFFU);
    zip_bytes[pos + 1] = static_cast<std::uint8_t>((forged >> 8U) & 0xFFU);
    zip_bytes[pos + 2] = static_cast<std::uint8_t>((forged >> 16U) & 0xFFU);
    zip_bytes[pos + 3] = static_cast<std::uint8_t>((forged >> 24U) & 0xFFU);
  };
  bool patched_lfh = false;
  bool patched_cdh = false;
  for (std::size_t i = 0; i + 46 <= zip_bytes.size(); ++i) {
    if (!patched_lfh && zip_bytes[i] == 0x50 && zip_bytes[i + 1] == 0x4b &&
        zip_bytes[i + 2] == 0x03 && zip_bytes[i + 3] == 0x04) {
      write_le32(i + 22); // Local File Header: uncompressed size
      patched_lfh = true;
    } else if (!patched_cdh && zip_bytes[i] == 0x50 && zip_bytes[i + 1] == 0x4b &&
               zip_bytes[i + 2] == 0x01 && zip_bytes[i + 3] == 0x02) {
      write_le32(i + 24); // Central Directory Header: uncompressed size
      patched_cdh = true;
    }
  }
  REQUIRE(patched_lfh);
  REQUIRE(patched_cdh);
}

constexpr std::string_view kSampleMilkA =
    "MILKDROP_PRESET_VERSION=201\n[preset00]\nfRating=3.0\nwarp_1=`shader_body { ret = "
    "tex2D(sampler_clouds, uv).xyz; }\n";
constexpr std::string_view kSampleMilkB =
    "MILKDROP_PRESET_VERSION=201\n[preset00]\nfRating=4.0\nwave_r=0.8\n";
constexpr std::string_view kBrokenMilk =
    "MILKDROP_PRESET_VERSION=201\n[preset00]\nBROKEN_SYNTAX_MARKER\n";

class SelectiveFailEngine final : public ports::IVisualizerEngine {
public:
  explicit SelectiveFailEngine(std::string fail_marker) : fail_marker_(std::move(fail_marker)) {}

  [[nodiscard]] ports::EngineCapabilities capabilities() const override {
    return {"selective-fake", false, false};
  }
  void submit_audio(const core::AudioFrame&) override {}
  bool load_preset(const ports::PresetRef& preset, const ports::Transition&) override {
    std::ifstream in(preset.path, std::ios::binary);
    if (!in) {
      return false;
    }
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return text.find(fail_marker_) == std::string::npos;
  }
  void render_frame(const core::FrameTime&, const ports::RenderTarget&) override {}
  void set_mesh_size(std::uint32_t, std::uint32_t) override {}
  void set_bass_reaction_percent(int) override {}
  void set_catch_up(bool) override {}

private:
  std::string fail_marker_;
};

class CountingPreferencesRepository final : public ports::IPresetRepository {
public:
  std::vector<core::PresetMetadata> list_presets() override {
    return {};
  }
  std::optional<std::string> read_preset_text(std::string_view) override {
    return std::nullopt;
  }
  bool save_preference(std::string_view, bool, bool) override {
    ++single_calls;
    return true;
  }
  bool save_preferences(std::span<const core::PresetMetadata> presets) override {
    ++batch_calls;
    saved.assign(presets.begin(), presets.end());
    return result;
  }
  int single_calls = 0;
  int batch_calls = 0;
  bool result = false;
  std::vector<core::PresetMetadata> saved;
};

} // namespace

TEST_CASE("preset import: valid .milk file, Flow mood, empty thumbnail, duplicate by content hash",
          "[import]") {
  TempDir tmp;
  const fs::path imported_dir = tmp.path / "imported";
  const fs::path milk_file = tmp.path / "Geiss - Cosmic Swirl!.milk";
  write_bytes(milk_file, kSampleMilkA);

  const ImportResult first =
      import_preset_paths(imported_dir, std::span<const fs::path>(&milk_file, 1));
  CHECK(first.added == 1U);
  CHECK(first.duplicates == 0U);
  CHECK(first.failed == 0U);
  CHECK(hosts::desktop::import_message(first, ui::Language::English) == "Added 1 visual");

  const std::vector<core::PresetMetadata> loaded = load_imported_presets(imported_dir);
  REQUIRE(loaded.size() == 1U);
  CHECK(loaded[0].imported);
  CHECK(loaded[0].name == "Cosmic Swirl!");
  CHECK(loaded[0].author == "Geiss");
  CHECK(!loaded[0].avg_motion.has_value());
  CHECK(core::mood_of(loaded[0]) == core::Mood::Flow);
  CHECK(loaded[0].thumbnail.empty());
  CHECK(fs::is_regular_file(loaded[0].path));

  // Same content under a different filename is detected as a duplicate by SHA-256 hash.
  const fs::path dup_file = tmp.path / "Renamed Copy.milk";
  write_bytes(dup_file, kSampleMilkA);
  const ImportResult second =
      import_preset_paths(imported_dir, std::span<const fs::path>(&dup_file, 1));
  CHECK(second.added == 0U);
  CHECK(second.duplicates == 1U);
  CHECK(second.failed == 0U);
  CHECK(hosts::desktop::import_message(second, ui::Language::English) == "Already in library");
  CHECK(load_imported_presets(imported_dir).size() == 1U);
}

TEST_CASE("preset import: valid .zip with presets and projectM textures", "[import]") {
  TempDir tmp;
  const fs::path imported_dir = tmp.path / "imported";
  const std::vector<std::uint8_t> zip_bytes = make_zip({
      {"presets/Artist - Pulse.milk", std::string(kSampleMilkA)},
      {"presets/Second.milk", std::string(kSampleMilkB)},
      {"textures/clouds.jpg", "\xFF\xD8\xFF\xE0jpegdata"},
  });
  const fs::path zip_path = tmp.path / "pack.zip";
  write_bytes(zip_path,
              std::string_view(reinterpret_cast<const char*>(zip_bytes.data()), zip_bytes.size()));

  const ImportResult res =
      import_preset_paths(imported_dir, std::span<const fs::path>(&zip_path, 1));
  CHECK(res.added == 2U);
  CHECK(res.textures_added == 1U);
  CHECK(res.failed == 0U);
  CHECK(hosts::desktop::import_message(res, ui::Language::English) == "Added 2 visuals");
  CHECK(fs::is_regular_file(imported_dir / "textures" / "clouds.jpg"));
}

TEST_CASE("preset import: rejects hostile zip bomb, path traversal, symlink, and wrong extension",
          "[import]") {
  TempDir tmp;
  const fs::path imported_dir = tmp.path / "imported";

  SECTION("zip bomb exceeding per-file limit") {
    ImportLimits tight;
    tight.max_file_bytes = 4096U;
    tight.max_total_bytes = 8192U;
    const std::string bomb_payload(65536U, 'A');
    const std::vector<std::uint8_t> zip_bytes = make_zip({{"bomb.milk", bomb_payload}});
    const ImportResult res = import_preset_bytes(imported_dir, "bomb.zip", zip_bytes, tight);
    CHECK(res.added == 0U);
    CHECK(res.failed == 1U);
    CHECK(load_imported_presets(imported_dir).empty());
  }

  SECTION("zip bomb with forged small m_uncomp_size header") {
    ImportLimits tight;
    tight.max_file_bytes = 4096U;
    tight.max_total_bytes = 8192U;
    const std::string bomb_payload(65536U, 'A');
    std::vector<std::uint8_t> zip_bytes = make_zip({{"forged.milk", bomb_payload}});
    forge_first_entry_uncomp_size(zip_bytes, 16U);
    const ImportResult res = import_preset_bytes(imported_dir, "forged.zip", zip_bytes, tight);
    CHECK(res.added == 0U);
    CHECK(res.failed == 1U);
    CHECK(load_imported_presets(imported_dir).empty());
  }

  SECTION("path traversal ../ entry") {
    std::vector<std::uint8_t> zip_bytes = make_zip({
        {"XX/escape.milk", std::string(kSampleMilkA)},
        {"sub/YY/ZZ/evil.milk", std::string(kSampleMilkB)},
        {"Q/abs/path.milk", std::string(kSampleMilkA)},
    });
    patch_zip_bytes(zip_bytes, "XX/", "../");
    patch_zip_bytes(zip_bytes, "YY/ZZ/", "../../");
    patch_zip_bytes(zip_bytes, "Q/abs/", "//abs/");
    const ImportResult res = import_preset_bytes(imported_dir, "traversal.zip", zip_bytes);
    CHECK(res.added == 0U);
    CHECK(res.failed == 3U);
    CHECK(load_imported_presets(imported_dir).empty());
  }

  SECTION("symlink inside zip and on disk") {
    std::vector<std::uint8_t> zip_bytes = make_zip({{"link.milk", "/etc/passwd"}});
    mark_first_entry_as_symlink(zip_bytes);
    const ImportResult zip_res = import_preset_bytes(imported_dir, "symlink.zip", zip_bytes);
    CHECK(zip_res.added == 0U);
    CHECK(zip_res.failed == 1U);

#if !defined(_WIN32)
    const fs::path target = tmp.path / "real.milk";
    const fs::path link = tmp.path / "sym.milk";
    write_bytes(target, kSampleMilkA);
    fs::create_symlink(target, link);
    const ImportResult disk_res =
        import_preset_paths(imported_dir, std::span<const fs::path>(&link, 1));
    CHECK(disk_res.added == 0U);
    CHECK(disk_res.failed == 1U);
#endif
  }

  SECTION("wrong extension and binary garbage .milk") {
    const std::vector<std::uint8_t> zip_bytes = make_zip({
        {"malware.exe", "MZ..."},
        {"script.sh", "#!/bin/sh"},
        {"notes.txt", "hello"},
        {"binary.milk", std::string("\0\1\2\3\0", 5)},
        {"good.milk", std::string(kSampleMilkB)},
    });
    const ImportResult res = import_preset_bytes(imported_dir, "mixed.zip", zip_bytes);
    CHECK(res.added == 1U);
    CHECK(res.failed == 4U);
    CHECK(hosts::desktop::import_message(res, ui::Language::English) ==
          "Added 1 visual. 4 could not be read");
  }

  SECTION("entry count limit") {
    ImportLimits tight;
    tight.max_entries = 2U;
    const std::vector<std::uint8_t> zip_bytes = make_zip({
        {"a.milk", std::string(kSampleMilkA)},
        {"b.milk", std::string(kSampleMilkB)},
        {"c.milk", "MILKDROP_PRESET_VERSION=201\n[preset00]\nwave_g=1\n"},
    });
    const ImportResult res = import_preset_bytes(imported_dir, "many.zip", zip_bytes, tight);
    CHECK(res.added == 0U);
    CHECK(res.failed == 1U);
  }
}

TEST_CASE("preset export liked then re-import without loss", "[import][export]") {
  TempDir tmp;
  const fs::path src_dir = tmp.path / "src";
  const fs::path tex_dir = src_dir / "textures";
  const fs::path preset_a = src_dir / "a.milk";
  const fs::path preset_b = src_dir / "b.milk";
  write_bytes(preset_a, kSampleMilkA);
  write_bytes(preset_b, kSampleMilkB);
  write_bytes(tex_dir / "clouds.jpg", "CLOUD_TEXTURE_BYTES");
  write_bytes(tex_dir / "unused.png", "UNUSED_TEXTURE_BYTES");

  std::vector<core::PresetMetadata> catalog{
      core::PresetMetadata{
          .id = "presets/a",
          .name = "Cosmic Swirl",
          .path = preset_a.string(),
          .tier = core::PresetTier::TvSafe,
          .favorite = true,
          .author = "Geiss & Rovastar",
      },
      core::PresetMetadata{
          .id = "presets/b",
          .name = "Not Liked",
          .path = preset_b.string(),
          .tier = core::PresetTier::TvSafe,
          .favorite = false,
          .author = "Someone",
      },
  };

  const fs::path export_zip = tmp.path / "liked.zip";
  const ExportResult exp =
      export_liked_to_file(catalog, std::span<const fs::path>(&tex_dir, 1), export_zip);
  REQUIRE(exp.ok);
  CHECK(exp.presets_exported == 1U);
  CHECK(exp.textures_exported == 1U);
  CHECK(hosts::desktop::export_message(exp, ui::Language::English) == "Exported 1 visual");

  // Re-import into a fresh imported directory and verify lossless metadata + texture.
  const fs::path dest_imported = tmp.path / "dest_imported";
  const ImportResult imp =
      import_preset_paths(dest_imported, std::span<const fs::path>(&export_zip, 1));
  CHECK(imp.added == 1U);
  CHECK(imp.textures_added == 1U);
  CHECK(imp.failed == 0U);

  const std::vector<core::PresetMetadata> reimported = load_imported_presets(dest_imported);
  REQUIRE(reimported.size() == 1U);
  CHECK(reimported[0].name == "Cosmic Swirl");
  CHECK(reimported[0].author == "Geiss & Rovastar");
  CHECK(reimported[0].favorite);
  REQUIRE(imp.favorite_ids.size() == 1U);
  CHECK(imp.favorite_ids[0] == reimported[0].id);
  CHECK(fs::is_regular_file(dest_imported / "textures" / "clouds.jpg"));
  CHECK(!fs::exists(dest_imported / "textures" / "unused.png"));

  // Re-importing the same export ZIP against a catalog that already has the bundled preset
  // deduplicates by content hash without creating a duplicate imported card, and returns the
  // existing bundled preset ID in favorite_ids.
  const fs::path dedup_imported = tmp.path / "dedup_imported";
  const ImportResult dedup =
      import_preset_paths(dedup_imported, std::span<const fs::path>(&export_zip, 1), {}, catalog);
  CHECK(dedup.added == 0U);
  CHECK(dedup.duplicates == 1U);
  CHECK(dedup.failed == 0U);
  REQUIRE(dedup.favorite_ids.size() == 1U);
  CHECK(dedup.favorite_ids[0] == "presets/a");
  CHECK(load_imported_presets(dedup_imported).empty());
}

TEST_CASE("preset export enforces ImportLimits and reports skipped presets", "[import][export]") {
  TempDir tmp;
  const fs::path ok_file = tmp.path / "ok.milk";
  const fs::path big_file = tmp.path / "big.milk";
  const fs::path missing_file = tmp.path / "missing.milk";
  write_bytes(ok_file, kSampleMilkB);
  write_bytes(big_file, std::string(8192U, 'X'));

  std::vector<core::PresetMetadata> catalog{
      core::PresetMetadata{.id = "p/ok",
                           .name = "Ok",
                           .path = ok_file.string(),
                           .tier = core::PresetTier::TvSafe,
                           .favorite = true},
      core::PresetMetadata{.id = "p/big",
                           .name = "Too Big",
                           .path = big_file.string(),
                           .tier = core::PresetTier::TvSafe,
                           .favorite = true},
      core::PresetMetadata{.id = "p/missing",
                           .name = "Missing",
                           .path = missing_file.string(),
                           .tier = core::PresetTier::TvSafe,
                           .favorite = true},
  };

  ImportLimits tight;
  tight.max_file_bytes = 2048U;
  std::vector<std::uint8_t> zip_bytes;
  const ExportResult exp = export_liked_to_bytes(catalog, {}, zip_bytes, tight);
  REQUIRE(exp.ok);
  CHECK(exp.presets_exported == 1U);
  CHECK(exp.presets_skipped == 2U);
  CHECK(hosts::desktop::export_message(exp, ui::Language::English) ==
        "Exported 1 visual. 2 skipped");

  // The exported archive must re-import cleanly under the same limits.
  const fs::path reimport_dir = tmp.path / "reimport";
  const ImportResult imp = import_preset_bytes(reimport_dir, "liked.zip", zip_bytes, tight);
  CHECK(imp.added == 1U);
  CHECK(imp.failed == 0U);
}

TEST_CASE("the total size limit is shared by paths and counts per file for descriptors",
          "[import]") {
  TempDir tmp;
  const std::vector<fs::path> paths{tmp.path / "a.milk", tmp.path / "b.milk"};
  write_bytes(paths[0], kSampleMilkA);
  write_bytes(paths[1], kSampleMilkB);
  ImportLimits tight;
  tight.max_total_bytes = kSampleMilkA.size();
  const ImportResult by_path = import_preset_paths(tmp.path / "paths", paths, tight);
  CHECK(by_path.added == 1U);
  CHECK(by_path.failed == 1U);

#if !defined(_WIN32)
  const auto open_all = [&paths] {
    std::vector<ImportFile> files;
    for (const fs::path& path : paths) {
      files.push_back({OwnedFd(::open(path.c_str(), O_RDONLY)), path.filename().string()});
    }
    files.push_back({OwnedFd{}, "none.milk"});
    return files;
  };
  const ImportResult by_fd = import_preset_fds(tmp.path / "fds", open_all(), tight);
  CHECK(by_fd.added == 2U);
  CHECK(by_fd.failed == 1U); // The one without a descriptor.

  tight.max_file_bytes = kSampleMilkB.size();
  const ImportResult too_big = import_preset_fds(tmp.path / "big", open_all(), tight);
  CHECK(too_big.added == 1U);
  CHECK(too_big.failed == 2U);
#endif
}

TEST_CASE("a cancelled import adds nothing more", "[import]") {
  TempDir tmp;
  const fs::path milk_file = tmp.path / "a.milk";
  write_bytes(milk_file, kSampleMilkA);
  const std::atomic<bool> cancel{true};
  const ImportResult result = import_preset_paths(
      tmp.path / "imported", std::span<const fs::path>(&milk_file, 1), {}, {}, &cancel);
  CHECK(result.added == 0U);
  CHECK(result.failed == 0U);
  CHECK_FALSE(fs::exists(tmp.path / "imported"));
}

TEST_CASE("an import whose manifest cannot be written leaves nothing and adds nothing",
          "[import]") {
  TempDir tmp;
  const fs::path imported_dir = tmp.path / "imported";
  fs::create_directories(imported_dir / "manifest.json" / "in the way");
  const auto zip = make_zip({{"presets/a.milk", std::string(kSampleMilkA)},
                             {"textures/clouds.png", "png"},
                             {"manifest.json", R"({"generated_by": "spectrae_export", "presets":
                               [{"path": "presets/a.milk", "name": "A"}]})"}});
  const ImportResult result = import_preset_bytes(imported_dir, "a.zip", zip);
  CHECK(result.added == 0U);
  CHECK(result.textures_added == 0U);
  CHECK(result.failed == 1U);
  CHECK(result.favorite_ids.empty());
  CHECK(fs::is_empty(imported_dir / "presets"));
  CHECK(fs::is_empty(imported_dir / "textures"));
}

TEST_CASE("a failed import puts back the texture it replaced", "[import]") {
  TempDir tmp;
  const fs::path imported_dir = tmp.path / "imported";
  const fs::path texture = imported_dir / "textures" / "clouds.png";
  const auto read = [&texture] {
    std::ifstream in(texture, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  };
  const auto files_beside = [&texture] {
    return std::distance(fs::directory_iterator(texture.parent_path()), fs::directory_iterator());
  };
  write_bytes(texture, "old");
  fs::create_directories(imported_dir / "manifest.json" / "in the way");
  const auto zip = make_zip({{"a.milk", std::string(kSampleMilkA)}, {"clouds.png", "new"}});

  CHECK(import_preset_bytes(imported_dir, "a.zip", zip).added == 0U);
  CHECK(read() == "old");
  CHECK(files_beside() == 1);

  fs::remove_all(imported_dir / "manifest.json");
  const ImportResult result = import_preset_bytes(imported_dir, "a.zip", zip);
  CHECK(result.added == 1U);
  CHECK(result.textures_added == 1U);
  CHECK(read() == "new");
  CHECK(files_beside() == 1);
}

TEST_CASE("an import that cannot replace a texture leaves nothing and adds nothing", "[import]") {
  TempDir tmp;
  const fs::path imported_dir = tmp.path / "imported";
  const fs::path textures = imported_dir / "textures";
  write_bytes(textures / "a.png", "old");
  fs::create_directories(textures / "b.png" / "in the way");
  const auto zip = make_zip({{"a.milk", std::string(kSampleMilkA)},
                             {"a.png", "new"},
                             {"b.png", "new"},
                             {"c.png", "new"}});
  const ImportResult result = import_preset_bytes(imported_dir, "a.zip", zip);
  CHECK(result.added == 0U);
  CHECK(result.textures_added == 0U);
  CHECK(result.failed == 1U);
  CHECK(load_imported_presets(imported_dir).empty());
  CHECK(fs::is_empty(imported_dir / "presets"));
  CHECK(std::distance(fs::directory_iterator(textures), fs::directory_iterator()) == 2);
  CHECK(fs::file_size(textures / "a.png") == 3U);
  std::ifstream old(textures / "a.png");
  CHECK(std::string(std::istreambuf_iterator<char>(old), {}) == "old");
}

TEST_CASE("cancelling never splits an archive", "[import]") {
  TempDir tmp;
  std::vector<std::pair<std::string, std::string>> entries;
  for (int i = 0; i < 200; ++i) {
    entries.emplace_back(std::to_string(i) + ".milk",
                         std::string(kSampleMilkB) + std::to_string(i) + "\n");
  }
  entries.emplace_back("textures/clouds.png", "png");
  const auto zip = make_zip(entries);
  const fs::path file = tmp.path / "pack.zip";
  write_bytes(file, {reinterpret_cast<const char*>(zip.data()), zip.size()});
  const fs::path imported_dir = tmp.path / "imported";

  std::atomic<bool> cancel{false};
  auto import = std::async(std::launch::async, [&] {
    return import_preset_paths(imported_dir, std::span<const fs::path>(&file, 1), {}, {}, &cancel);
  });
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
  while (!fs::exists(imported_dir / "presets") && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::yield();
  }
  cancel = true; // While the presets are being written.
  const ImportResult result = import.get();
  CHECK(result.added == 200U);
  CHECK(result.textures_added == 1U);
  CHECK(load_imported_presets(imported_dir).size() == 200U);
  CHECK(fs::exists(imported_dir / "textures" / "clouds.png"));
}

TEST_CASE("imported manifest rejects unsafe thumbnail paths", "[import]") {
  TempDir tmp;
  const fs::path imported_dir = tmp.path / "imported";
  write_bytes(imported_dir / "presets" / "good.milk", kSampleMilkB);
  write_bytes(imported_dir / "manifest.json", R"({
    "version": 1,
    "generated_by": "spectrae_import",
    "presets": [
      {
        "id": "imported/good",
        "name": "Good",
        "author": "",
        "path": "presets/good.milk",
        "tier": "tv-safe",
        "thumbnail": "../../etc/passwd"
      }
    ]
  })");
  const auto loaded = load_imported_presets(imported_dir);
  REQUIRE(loaded.size() == 1U);
  CHECK(loaded[0].thumbnail.empty());
  CHECK(!save_imported_thumbnail(imported_dir, "imported/good", "../escape.jpg"));
  CHECK(save_imported_thumbnail(imported_dir, "imported/good", "thumbnails/good.jpg"));
  const auto after = load_imported_presets(imported_dir);
  REQUIRE(after.size() == 1U);
  CHECK(after[0].thumbnail == "thumbnails/good.jpg");
}

TEST_CASE("broken imported preset is reported, not deleted", "[import]") {
  TempDir tmp;
  const fs::path imported_dir = tmp.path / "imported";
  const fs::path broken_file = tmp.path / "Broken Visual.milk";
  const fs::path good_file = tmp.path / "Good Visual.milk";
  write_bytes(broken_file, kBrokenMilk);
  write_bytes(good_file, kSampleMilkB);

  const std::vector<fs::path> inputs{broken_file, good_file};
  const ImportResult imp = import_preset_paths(imported_dir, inputs);
  REQUIRE(imp.added == 2U);

  CombinedPresetRepository repo(nullptr, imported_dir, tmp.path / "preferences.json");
  SelectiveFailEngine engine("BROKEN_SYNTAX_MARKER");
  app::Director director(nullptr, &engine, &repo);

  std::vector<std::string> reported;
  director.set_on_preset_broken(
      [&reported](const core::PresetMetadata& p) { reported.push_back(p.name); });

  const auto presets = repo.list_presets();
  REQUIRE(presets.size() == 2U);
  const std::string broken_id = presets[0].id;
  const fs::path broken_disk_path = presets[0].path;

  CHECK(director.select_preset(broken_id));
  REQUIRE(reported.size() == 1U);
  CHECK(reported[0] == "Broken Visual");
  // The file is still on disk and still in the repository (reported, not deleted).
  CHECK(fs::is_regular_file(broken_disk_path));
  CHECK(repo.list_presets().size() == 2U);
}

TEST_CASE("pack update preserves imports, likes, and hidden state", "[import]") {
  TempDir tmp;
  const fs::path pack_dir = tmp.path / "pack";
  const fs::path imported_dir = tmp.path / "imported";
  const fs::path prefs_path = tmp.path / "preferences.json";

  write_bytes(pack_dir / "presets" / "bundled_a.milk", kSampleMilkA);
  write_bytes(pack_dir / "manifest.json", R"({
    "version": 1,
    "presets": [
      {"id": "presets/bundled_a", "name": "Bundled A", "path": "presets/bundled_a.milk", "tier": "tv-safe"}
    ]
  })");

  const fs::path user_milk = tmp.path / "User Visual.milk";
  write_bytes(user_milk, kSampleMilkB);
  REQUIRE(import_preset_paths(imported_dir, std::span<const fs::path>(&user_milk, 1)).added == 1U);

  auto make_repo = [&]() {
    auto bundled = std::make_unique<hosts::desktop::PathResolvingRepository>(
        std::make_unique<PresetManifestRepository>(pack_dir / "manifest.json", prefs_path),
        pack_dir);
    return CombinedPresetRepository(std::move(bundled), imported_dir, prefs_path);
  };

  {
    CombinedPresetRepository repo = make_repo();
    const auto all = repo.list_presets();
    REQUIRE(all.size() == 2U);
    const std::string imported_id = all[1].id;
    CHECK(repo.save_preference("presets/bundled_a", false, true)); // Hide bundled A
    CHECK(repo.save_preference(imported_id, true, false));         // Like imported visual
    CHECK(repo.save_thumbnail(imported_id, "thumbnails/user.jpg"));
  }

  // Simulate a pack update replacing pack_dir/manifest.json with v2 (keeping bundled_a, adding
  // bundled_b).
  write_bytes(pack_dir / "presets" / "bundled_b.milk", kSampleMilkB);
  write_bytes(pack_dir / "manifest.json", R"({
    "version": 1,
    "presets": [
      {"id": "presets/bundled_a", "name": "Bundled A", "path": "presets/bundled_a.milk", "tier": "tv-safe"},
      {"id": "presets/bundled_b", "name": "Bundled B", "path": "presets/bundled_b.milk", "tier": "tv-safe"}
    ]
  })");

  CombinedPresetRepository updated = make_repo();
  const auto after = updated.list_presets();
  REQUIRE(after.size() == 3U);
  CHECK(after[0].id == "presets/bundled_a");
  CHECK(after[0].banned);
  CHECK(after[1].id == "presets/bundled_b");
  CHECK(!after[1].banned);
  CHECK(after[2].imported);
  CHECK(after[2].favorite);
  CHECK(!after[2].banned);
  CHECK(after[2].thumbnail == "thumbnails/user.jpg");
}

TEST_CASE("the combined repository keeps the likes and hides of a built-in visual",
          "[import][spectrum]") {
  TempDir tmp;
  const fs::path imported_dir = tmp.path / "imported";
  const fs::path user_milk = tmp.path / "User Visual.milk";
  write_bytes(user_milk, kSampleMilkB);
  REQUIRE(import_preset_paths(imported_dir, std::span<const fs::path>(&user_milk, 1)).added == 1U);
  const auto make_repo = [&] {
    auto bundled = std::make_unique<hosts::desktop::BuiltinPresetRepository>(
        std::vector<core::PresetMetadata>{{.id = "pack", .name = "Pack", .path = "pack.milk"}});
    return CombinedPresetRepository(std::move(bundled), imported_dir, tmp.path / "preferences.json",
                                    {hosts::desktop::spectrum_bars_preset()});
  };

  CombinedPresetRepository repo = make_repo();
  auto all = repo.list_presets();
  REQUIRE(all.size() == 3U); // The pack, the built-in ones, then the user's.
  CHECK(all[0].id == "pack");
  CHECK(all[1].id == hosts::desktop::kSpectrumBarsId);
  CHECK(all[1].built_in);
  CHECK(all[2].imported);
  REQUIRE(repo.save_preference(hosts::desktop::kSpectrumBarsId, true, false));
  CHECK(make_repo().list_presets()[1].favorite);
  REQUIRE(repo.save_preference(hosts::desktop::kSpectrumBarsId, false, true));
  all = make_repo().list_presets();
  CHECK(all[1].banned);
  CHECK_FALSE(all[1].favorite);
}

TEST_CASE("an export leaves out the built-in visual without calling it skipped",
          "[export][spectrum]") {
  TempDir tmp;
  const fs::path file = tmp.path / "a.milk";
  write_bytes(file, kSampleMilkA);
  core::PresetMetadata bars = hosts::desktop::spectrum_bars_preset();
  bars.favorite = true;
  const std::vector<core::PresetMetadata> catalog{
      bars, {.id = "a", .name = "A", .path = file.string(), .favorite = true}};
  const ExportResult result = export_liked_to_file(catalog, {}, tmp.path / "liked.zip");
  REQUIRE(result.ok);
  CHECK(result.presets_exported == 1U);
  CHECK(result.presets_skipped == 0U);
}

TEST_CASE("desktop CLI parses repeatable --import flags and controller wires Settings rows",
          "[import][desktop]") {
  const std::vector<std::string_view> args = {"--import", "a.milk", "--import", "pack.zip"};
  const auto parsed = hosts::desktop::parse_cli(args);
  REQUIRE(parsed.options.has_value());
  REQUIRE(parsed.options->import_paths.size() == 2U);
  CHECK(parsed.options->import_paths[0] == "a.milk");
  CHECK(parsed.options->import_paths[1] == "pack.zip");

  hosts::desktop::DesktopController controller(true);
  controller.dispatch(ui::UiAction::OpenScreen, {.screen = ui::UiScreen::Settings});
  CHECK(controller.dispatch(ui::UiAction::ImportVisuals) ==
        hosts::desktop::HostRequest::ImportVisuals);
  // With nothing to export there is no button, and the action opens no dialog.
  CHECK(controller.dispatch(ui::UiAction::ExportLiked) == hosts::desktop::HostRequest::None);
  CHECK(controller.state().message == ui::UiMessage::None);

  controller.show_status_message("Added 12 visuals. 2 could not be read");
  CHECK(controller.state().message == ui::UiMessage::Custom);
  CHECK(controller.state().custom_message == "Added 12 visuals. 2 could not be read");
}

TEST_CASE("Preset repository wrappers forward preference batches", "[adapters][preset_manifest]") {
  auto inner = std::make_unique<CountingPreferencesRepository>();
  auto* counted = inner.get();
  std::unique_ptr<ports::IPresetRepository> wrapper;
  SECTION("Combined repository without a preferences path") {
    wrapper = std::make_unique<CombinedPresetRepository>(std::move(inner), fs::path{}, fs::path{});
  }
  SECTION("Path resolving repository") {
    wrapper =
        std::make_unique<hosts::desktop::PathResolvingRepository>(std::move(inner), fs::path{});
  }
  std::vector<core::PresetMetadata> batch(2);
  batch[0].id = "liked";
  batch[0].favorite = true;
  batch[1].id = "hidden";
  batch[1].banned = true;
  CHECK_FALSE(wrapper->save_preferences(batch));
  CHECK(counted->batch_calls == 1);
  CHECK(counted->single_calls == 0);
  REQUIRE(counted->saved.size() == 2);
  CHECK(counted->saved[0].id == "liked");
  CHECK(counted->saved[0].favorite);
  CHECK(counted->saved[1].id == "hidden");
  CHECK(counted->saved[1].banned);
}
