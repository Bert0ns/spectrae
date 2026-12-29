#include "shell/preferences_keeper.hpp"

#include "adapters/preset_manifest/combined_preset_repository.hpp"
#include "app/session.hpp"
#include "core/preset_catalog.hpp"
#include "hosts/desktop/user_data.hpp"
#include "ports/i_clock.hpp"
#include "shell/host_support.hpp"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#if !defined(_WIN32)
#include <sys/stat.h>
#endif

namespace spectrae {
namespace {

namespace fs = std::filesystem;
using shell::PreferencesKeeper;

struct Storage {
  std::error_code ec;
  hosts::desktop::TemporaryDirectory tmp{fs::temp_directory_path(), "spectrae-preferences-", ec};
  fs::path file = tmp.path() / "preferences.json";

  // The visuals "a" and "b" as a host lists them.
  std::unique_ptr<ports::IPresetRepository> repository() const {
    return std::make_unique<adapters::preset_manifest::CombinedPresetRepository>(
        nullptr, fs::path{}, file,
        std::vector<core::PresetMetadata>{{.id = "a", .name = "A", .path = ""},
                                          {.id = "b", .name = "B", .path = ""}});
  }
  std::vector<core::PresetMetadata> stored() const {
    return repository()->list_presets();
  }
};

// Ticks like a render loop for `time`, or until a save fails.
bool fails_within(PreferencesKeeper& keeper, std::chrono::milliseconds time) {
  const auto deadline = std::chrono::steady_clock::now() + time;
  while (std::chrono::steady_clock::now() < deadline) {
    if (!keeper.tick()) {
      return true;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  return false;
}

TEST_CASE("likes and hidden visuals are saved after the call returns", "[desktop][preferences]") {
  const Storage storage;
  PreferencesKeeper keeper(storage.file);
  const auto repository = keeper.wrap(storage.repository());
  ports::FixedClock clock(1.0);
  app::Session session(clock, nullptr, nullptr, repository.get());
  app::UserLibrary& library = session.library();
  REQUIRE(library.set_favorite("a", true));
  REQUIRE(library.set_favorite("b", true));
  CHECK_FALSE(fs::exists(storage.file)); // No storage on the render thread.
  CHECK(keeper.tick());
  REQUIRE(library.set_favorite("a", false)); // While the first save may still run.
  REQUIRE(keeper.flush());
  CHECK_FALSE(storage.stored()[0].favorite);
  CHECK(storage.stored()[1].favorite);
}

TEST_CASE("likes left when the app closes are saved", "[desktop][preferences]") {
  const Storage storage;
  {
    PreferencesKeeper keeper(storage.file);
    REQUIRE(keeper.wrap(storage.repository())->save_preference("b", true, true));
  }
  CHECK(storage.stored()[1].favorite);
  CHECK(storage.stored()[1].banned);
}

TEST_CASE("a failed save is reported once and kept for the next try", "[desktop][preferences]") {
  const Storage storage;
  // A folder where the temporary file goes makes every save fail.
  const fs::path obstacle = storage.file.string() + ".tmp";
  fs::create_directories(obstacle / "in the way");
  PreferencesKeeper keeper(storage.file);
  const auto repository = keeper.wrap(storage.repository());
  REQUIRE(repository->save_preference("a", true, false));
  CHECK(fails_within(keeper, std::chrono::seconds(20)));
  CHECK_FALSE(fails_within(keeper, std::chrono::milliseconds(50)));
  CHECK_FALSE(keeper.flush());
  CHECK(repository->list_presets()[0].favorite); // A rebuilt engine stack still has the like.

  fs::remove_all(obstacle);
  REQUIRE(repository->save_preference("b", true, false));
  REQUIRE(keeper.flush());
  CHECK(storage.stored()[0].favorite);
  CHECK(storage.stored()[1].favorite);
}

#if !defined(_WIN32)
TEST_CASE("listing the visuals does not wait for a save", "[desktop][preferences]") {
  // The save blocks on opening this pipe until someone reads it.
  const Storage storage;
  const fs::path temporary = storage.file.string() + ".tmp";
  REQUIRE(::mkfifo(temporary.c_str(), 0600) == 0);
  PreferencesKeeper keeper(storage.file);
  const auto repository = keeper.wrap(storage.repository());
  REQUIRE(repository->save_preference("a", true, false));
  REQUIRE(keeper.tick());
  REQUIRE(repository->save_preference("b", false, true)); // Not even started.

  const auto listed = repository->list_presets(); // Would hang here.
  CHECK(listed[0].favorite);
  CHECK(listed[1].banned);
  CHECK_FALSE(fs::exists(storage.file));

  std::ifstream reader(temporary); // Lets the save go on.
  const std::string written((std::istreambuf_iterator<char>(reader)),
                            std::istreambuf_iterator<char>());
  CHECK(written.find("\"a\"") != std::string::npos);
  reader.close();
  // The pipe has become preferences.json: make room for a real one.
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
  while (!fs::exists(storage.file) && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  fs::remove(storage.file);
  CHECK(keeper.flush());
  CHECK(storage.stored()[1].banned);
}
#endif

TEST_CASE("without a file the keeper leaves the repository alone", "[desktop][preferences]") {
  const Storage storage;
  PreferencesKeeper keeper{fs::path{}};
  auto inner = storage.repository();
  const auto* const raw = inner.get();
  CHECK(keeper.wrap(std::move(inner)).get() == raw);
  CHECK(keeper.tick());
  CHECK(keeper.flush());
}

} // namespace
} // namespace spectrae
