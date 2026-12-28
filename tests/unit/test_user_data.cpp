#include "hosts/desktop/user_data.hpp"

#include "adapters/preset_manifest/combined_preset_repository.hpp"
#include "adapters/preset_manifest/preset_import_export.hpp"
#include "hosts/desktop/host_support.hpp"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace spectrae {
namespace {

namespace fs = std::filesystem;
using hosts::desktop::copy_user_data;
using hosts::desktop::DesktopCliOptions;
using hosts::desktop::user_data_paths;
using hosts::desktop::UserDataPaths;
using hosts::desktop::uses_user_folder;

struct TempDir {
  fs::path path;

  TempDir() {
    path = fs::temp_directory_path() /
           ("spectrae_user_data_test_" +
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(path);
  }

  ~TempDir() {
    std::error_code ec;
    fs::remove_all(path, ec);
  }
};

void write_file(const fs::path& path, std::string_view text) {
  fs::create_directories(path.parent_path());
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out << text;
  REQUIRE(static_cast<bool>(out));
}

std::string read_file(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

// What a release before #223 left in the presets folder of the program.
void write_old_data(const fs::path& dir) {
  write_file(dir / "settings.json", "old settings");
  write_file(dir / "preferences.json", "old likes");
  write_file(dir / "imported" / "manifest.json", "old imports");
  write_file(dir / "imported" / "presets" / "a.milk", "old preset");
}

const fs::path kPack = fs::path("pack") / "manifest.json";
const fs::path kUserDir = fs::path("user") / "Spectrae";

void check_all_in(const UserDataPaths& paths, const fs::path& dir) {
  CHECK(paths.preferences == dir / "preferences.json");
  CHECK(paths.settings == dir / "settings.json");
  CHECK(paths.imported_dir == dir / "imported");
}

TEST_CASE("only a packaged build's normal run uses the user's folder", "[desktop][user-data]") {
  DesktopCliOptions options;
  CHECK(uses_user_folder(options, true));
  CHECK_FALSE(uses_user_folder(options, false)); // A source build.

  options.selftest = true;
  CHECK_FALSE(uses_user_folder(options, true));

  options.selftest = false;
  options.prefs = fs::path("home") / "likes.json";
  CHECK_FALSE(uses_user_folder(options, true));
}

TEST_CASE("user data goes beside --prefs, else to the user's folder, else beside the manifest",
          "[desktop][user-data]") {
  DesktopCliOptions options;
  check_all_in(user_data_paths(options, kPack, kUserDir), kUserDir);
  check_all_in(user_data_paths(options, kPack, {}), "pack");
  CHECK(user_data_paths(options, fs::path("manifest.json"), {}).settings == "settings.json");

  options.prefs = fs::path("home") / "likes.json";
  const UserDataPaths paths = user_data_paths(options, kPack, kUserDir);
  CHECK(paths.preferences == *options.prefs);
  CHECK(paths.settings == fs::path("home") / "settings.json");
  CHECK(paths.imported_dir == fs::path("home") / "imported");
}

TEST_CASE("a source build playing the fixtures stores nothing", "[desktop][user-data]") {
  const UserDataPaths paths = user_data_paths({}, std::nullopt, {});
  CHECK(paths.preferences.empty());
  CHECK(paths.settings.empty());
  CHECK(paths.imported_dir.empty());
}

TEST_CASE("the first start copies the data next to the program and keeps it",
          "[desktop][user-data]") {
  const TempDir temp;
  const fs::path old_dir = temp.path / "program";
  const fs::path user_dir = temp.path / "user";
  write_old_data(old_dir);

  CHECK(copy_user_data(old_dir, user_dir).empty());

  for (const fs::path& dir : {old_dir, user_dir}) {
    CHECK(read_file(dir / "settings.json") == "old settings");
    CHECK(read_file(dir / "preferences.json") == "old likes");
    CHECK(read_file(dir / "imported" / "manifest.json") == "old imports");
    CHECK(read_file(dir / "imported" / "presets" / "a.milk") == "old preset");
  }
}

TEST_CASE("copying never overwrites data already in the user's folder", "[desktop][user-data]") {
  const TempDir temp;
  const fs::path old_dir = temp.path / "program";
  const fs::path user_dir = temp.path / "user";
  write_old_data(old_dir);
  write_file(user_dir / "settings.json", "new settings");
  write_file(user_dir / "imported" / "manifest.json", "new imports");

  CHECK(copy_user_data(old_dir, user_dir).empty());

  CHECK(read_file(user_dir / "settings.json") == "new settings");
  CHECK(read_file(user_dir / "preferences.json") == "old likes"); // It had none.
  CHECK(read_file(user_dir / "imported" / "manifest.json") == "new imports");
  // imported/ is one item: its manifest would not list files added to it.
  CHECK_FALSE(fs::exists(user_dir / "imported" / "presets"));
}

TEST_CASE("migration preserves data created after staging", "[desktop][user-data]") {
  const TempDir temp;
  const fs::path old_dir = temp.path / "program";
  const fs::path user_dir = temp.path / "user";
  write_old_data(old_dir);
  write_file(user_dir / "settings.json.tmp", "settings writer");
  write_file(user_dir / "preferences.json.tmp", "preferences writer");

  CHECK(copy_user_data(old_dir, user_dir, [&](const fs::path& target) {
          if (target.filename() == "imported") {
            fs::create_directory(target);
          } else {
            write_file(target, "new data");
          }
        }).empty());

  CHECK(read_file(user_dir / "settings.json") == "new data");
  CHECK(read_file(user_dir / "preferences.json") == "new data");
  CHECK(fs::is_empty(user_dir / "imported"));
  CHECK(read_file(user_dir / "settings.json.tmp") == "settings writer");
  CHECK(read_file(user_dir / "preferences.json.tmp") == "preferences writer");
}

TEST_CASE("migration reports a legacy path it cannot inspect", "[desktop][user-data]") {
  const TempDir temp;
  const fs::path source = temp.path / "settings.json";
  std::error_code ec;
  fs::create_symlink(source, source, ec);
  if (ec) {
    SKIP("cannot create a symlink here");
  }
  CHECK(copy_user_data(temp.path, temp.path / "user") == std::vector<std::string>{"settings.json"});
}

TEST_CASE("a program folder without data copies nothing", "[desktop][user-data]") {
  const TempDir temp;
  fs::create_directories(temp.path / "program");

  CHECK(copy_user_data(temp.path / "program", temp.path / "user").empty());
  CHECK_FALSE(fs::exists(temp.path / "user"));
}

TEST_CASE("a copy that fails is reported", "[desktop][user-data]") {
  const TempDir temp;
  write_old_data(temp.path / "program");
  write_file(temp.path / "user", "a file where the folder should be");

  CHECK(copy_user_data(temp.path / "program", temp.path / "user") ==
        std::vector<std::string>{"settings.json", "preferences.json", "imported"});
}

TEST_CASE("a half copied folder is not left behind, so the next start copies it",
          "[desktop][user-data]") {
  const TempDir temp;
  const fs::path old_dir = temp.path / "program";
  const fs::path user_dir = temp.path / "user";
  write_old_data(old_dir);
  const fs::path dangling = old_dir / "imported" / "presets" / "gone.milk";
  std::error_code ec;
  fs::create_symlink(temp.path / "missing", dangling, ec);
  if (ec) {
    SKIP("cannot create a symlink here");
  }

  CHECK(copy_user_data(old_dir, user_dir) == std::vector<std::string>{"imported"});
  CHECK_FALSE(fs::exists(user_dir / "imported"));
  CHECK(std::distance(fs::directory_iterator(user_dir), fs::directory_iterator{}) == 2);

  fs::remove(dangling);
  CHECK(copy_user_data(old_dir, user_dir).empty());
  CHECK(read_file(user_dir / "imported" / "presets" / "a.milk") == "old preset");
}

TEST_CASE("preferences without a file stay in the repository for the run", "[desktop][user-data]") {
  using adapters::preset_manifest::CombinedPresetRepository;
  constexpr auto in_memory = CombinedPresetRepository::WithoutPreferencesFile::KeepInMemory;
  core::PresetMetadata bundled;
  bundled.id = "bundled";
  core::PresetMetadata built_in;
  built_in.id = "built-in";
  const auto make_repo = [&] {
    return CombinedPresetRepository(
        std::make_unique<hosts::desktop::BuiltinPresetRepository>(std::vector{bundled}), {}, {},
        {built_in}, in_memory);
  };

  auto repo = make_repo();
  REQUIRE(repo.save_preference(bundled.id, true, false));
  REQUIRE(repo.save_preference(built_in.id, false, true));
  CHECK(repo.list_presets().at(0).favorite);
  CHECK(repo.list_presets().at(1).banned);

  auto next_run = make_repo();
  CHECK_FALSE(next_run.list_presets().at(0).favorite);
  CHECK_FALSE(next_run.list_presets().at(1).banned);
}

TEST_CASE("imported visuals and their likes still work after the copy", "[desktop][user-data]") {
  const TempDir temp;
  const fs::path old_dir = temp.path / "program";
  const fs::path user_dir = temp.path / "user";
  write_file(temp.path / "mine.milk", "[preset00]\nfDecay=0.98\n");
  const std::vector<fs::path> files{temp.path / "mine.milk"};
  const auto imported = adapters::preset_manifest::import_preset_paths(old_dir / "imported", files);
  REQUIRE(imported.errors.empty());
  adapters::preset_manifest::CombinedPresetRepository before(nullptr, old_dir / "imported",
                                                             old_dir / "preferences.json");
  const std::string id = before.list_presets().at(0).id;
  REQUIRE(before.save_preference(id, true, false));

  REQUIRE(copy_user_data(old_dir, user_dir).empty());
  fs::remove_all(old_dir); // The user deletes the old version.

  adapters::preset_manifest::CombinedPresetRepository after(nullptr, user_dir / "imported",
                                                            user_dir / "preferences.json");
  const std::vector<core::PresetMetadata> presets = after.list_presets();
  REQUIRE(presets.size() == 1);
  CHECK(presets[0].id == id);
  CHECK(presets[0].favorite);
  CHECK(fs::is_regular_file(presets[0].path));
  CHECK(after.read_preset_text(id) == "[preset00]\nfDecay=0.98\n");
}

} // namespace
} // namespace spectrae
