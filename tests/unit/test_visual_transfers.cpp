#include "hosts/desktop/visual_transfers.hpp"

#include "adapters/preset_manifest/combined_preset_repository.hpp"
#include "adapters/preset_manifest/preset_import_export.hpp"
#include "app/director.hpp"
#include "contract/null_visualizer_engine.hpp"
#include "core/preset_catalog.hpp"
#include "hosts/desktop/host_support.hpp"
#include "hosts/desktop/preferences_keeper.hpp"
#include "hosts/desktop/user_data.hpp"
#include "ui/language.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#if !defined(_WIN32)
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace spectrae {
namespace {

namespace fs = std::filesystem;
using adapters::preset_manifest::CombinedPresetRepository;
using adapters::preset_manifest::load_imported_presets;
using hosts::desktop::TransferReport;
using hosts::desktop::VisualTransfers;

constexpr std::string_view kMilk = "MILKDROP_PRESET_VERSION=201\n[preset00]\nfRating=3.0\n";
constexpr auto kDeadline = std::chrono::seconds(20);

// A folder with one bundled visual, and the catalog and transfers a host would build on it.
struct Library {
  std::error_code ec;
  hosts::desktop::TemporaryDirectory tmp{fs::temp_directory_path(), "spectrae-transfers-", ec};
  fs::path imported_dir = tmp.path() / "imported";
  fs::path preferences = tmp.path() / "preferences.json";
  fs::path bundled = write("bundled.milk", std::string(kMilk) + "bundled=1\n");
  hosts::desktop::PreferencesKeeper keeper{preferences};
  std::unique_ptr<ports::IPresetRepository> repository = keeper.wrap(make_repository());
  app::Director director{nullptr, nullptr, repository.get()};
  std::optional<VisualTransfers> transfers{std::in_place, imported_dir, keeper,
                                           std::vector<fs::path>{}};

  fs::path write(const std::string& name, std::string_view content) const {
    const fs::path path = tmp.path() / name;
    std::ofstream(path, std::ios::binary) << content;
    return path;
  }

  std::unique_ptr<CombinedPresetRepository> make_repository() const {
    return std::make_unique<CombinedPresetRepository>(
        std::make_unique<hosts::desktop::BuiltinPresetRepository>(std::vector<core::PresetMetadata>{
            {.id = "bundled", .name = "Bundled", .path = bundled.string()}}),
        imported_dir, preferences);
  }

  // Ticks like a render loop until something finishes.
  std::string wait_for_message(app::Director& shown) {
    const auto deadline = std::chrono::steady_clock::now() + kDeadline;
    while (std::chrono::steady_clock::now() < deadline) {
      if (const auto report = transfers->tick(shown, ui::Language::English)) {
        return report->message;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return "(timed out)";
  }
  std::string wait_for_message() {
    return wait_for_message(director);
  }

  std::vector<core::PresetMetadata> catalog() const {
    return director.catalog().presets();
  }

  std::size_t imported_in_catalog() const {
    return static_cast<std::size_t>(std::ranges::count_if(
        director.catalog().presets(), [](const auto& preset) { return preset.imported; }));
  }

  // The names in imported/presets/, whatever they are.
  std::size_t files_on_disk() const {
    std::error_code missing;
    const fs::directory_iterator dir(imported_dir / "presets", missing);
    return missing ? 0U : static_cast<std::size_t>(std::distance(begin(dir), end(dir)));
  }
};

TEST_CASE("transfers import files chosen together and skip copies of bundled visuals",
          "[import][transfers]") {
  Library library;
  library.transfers->import_paths(
      {library.write("a.milk", std::string(kMilk) + "a=1\n"),
       library.write("b.milk", std::string(kMilk) + "b=1\n"),
       library.write("copy of bundled.milk", std::string(kMilk) + "bundled=1\n"),
       library.write("copy of a.milk", std::string(kMilk) + "a=1\n")});
  CHECK(library.wait_for_message() == "Added 2 visuals. 2 already in library");
  CHECK_FALSE(library.transfers->importing());
  CHECK(library.imported_in_catalog() == 2U);
  CHECK_FALSE(library.transfers->tick(library.director, ui::Language::English).has_value());
}

TEST_CASE("an export queued behind an import holds what the import liked",
          "[import][export][transfers]") {
  const Library source;
  std::vector<core::PresetMetadata> liked{
      {.id = "x",
       .name = "Shared",
       .path = source.write("x.milk", std::string(kMilk) + "x=1\n").string(),
       .favorite = true}};
  const fs::path shared = source.tmp.path() / "shared.zip";
  REQUIRE(adapters::preset_manifest::export_liked_to_file(liked, {}, shared).ok);

  Library library;
  const fs::path out = library.tmp.path() / "liked.zip";
  library.transfers->import_paths({shared});
  library.transfers->export_to_path(out, library.catalog());
  CHECK(library.wait_for_message() == "Added 1 visual");
  CHECK_FALSE(fs::exists(library.preferences)); // The frame that ends the import saves nothing.
  CHECK(library.wait_for_message() == "Exported 1 visual");
  CHECK(fs::is_regular_file(out));
  // The like is stored too.
  REQUIRE(library.keeper.flush());
  const auto stored = library.make_repository()->list_presets();
  REQUIRE(stored.size() == 2U);
  CHECK(stored[1].favorite);
}

TEST_CASE("a failed export is reported with its reason for the log", "[export][transfers]") {
  Library library;
  library.transfers->export_to_path(library.tmp.path() / "liked.zip", library.catalog());
  std::optional<TransferReport> report;
  const auto deadline = std::chrono::steady_clock::now() + kDeadline;
  while (!report && std::chrono::steady_clock::now() < deadline) {
    report = library.transfers->tick(library.director, ui::Language::English);
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  REQUIRE(report.has_value());
  CHECK(report->message == "No liked visuals to export");
  CHECK_FALSE(report->error.empty());
}

TEST_CASE("a visual imported again is still hidden", "[import][transfers]") {
  Library library;
  const fs::path file = library.write("a.milk", std::string(kMilk) + "a=1\n");
  library.transfers->import_paths({file});
  REQUIRE(library.wait_for_message() == "Added 1 visual");
  const std::string id = library.director.catalog().presets().back().id;
  REQUIRE(library.director.hide({&id, 1}));
  REQUIRE(library.keeper.flush());

  fs::remove_all(library.imported_dir);
  app::Director fresh(nullptr, nullptr, library.repository.get());
  REQUIRE(fresh.catalog().find(id) == nullptr);
  library.transfers->import_paths({file});
  REQUIRE(library.wait_for_message(fresh) == "Added 1 visual");
  REQUIRE(fresh.catalog().find(id) != nullptr);
  CHECK(fresh.catalog().find(id)->banned);
}

TEST_CASE("an import that ends on the native engine adds nothing it cannot play",
          "[import][transfers]") {
  Library library;
  contract::NullVisualizerEngine native;
  app::Director fallback(nullptr, &native, nullptr);
  library.transfers->import_paths({library.write("a.milk", kMilk)});
  CHECK(library.wait_for_message(fallback) == "Added 1 visual");
  CHECK(fallback.catalog().presets().empty());
  CHECK(load_imported_presets(library.imported_dir).size() == 1U); // For the next start.
}

TEST_CASE("without a folder for imports nothing is imported", "[import][transfers]") {
  Library library;
  library.transfers.emplace(fs::path{}, library.keeper, std::vector<fs::path>{});
  library.transfers->import_paths({library.write("a.milk", kMilk)});
  CHECK_FALSE(library.transfers->tick(library.director, ui::Language::English).has_value());
  CHECK_FALSE(library.transfers->importing());
}

#if !defined(_WIN32)
using adapters::preset_manifest::ImportFile;
using adapters::preset_manifest::OwnedFd;

// A file whose data comes slowly, like one a document provider downloads.
struct SlowFile {
  OwnedFd reader;
  OwnedFd writer;

  SlowFile() {
    int ends[2] = {-1, -1};
    REQUIRE(::pipe(ends) == 0);
    reader = OwnedFd(ends[0]);
    writer = OwnedFd(ends[1]);
    REQUIRE(::fcntl(writer.get(), F_SETFL, O_NONBLOCK) == 0);
  }

  // More than a pipe holds, so it returns true only once the import is reading this file.
  [[nodiscard]] bool fill_until_read() const {
    const std::string block(4096, 'x');
    const auto deadline = std::chrono::steady_clock::now() + kDeadline;
    std::size_t left = std::size_t{256} * 1024U;
    while (left > 0U && std::chrono::steady_clock::now() < deadline) {
      if (::write(writer.get(), block.data(), block.size()) == static_cast<ssize_t>(block.size())) {
        left -= block.size();
      } else {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
    }
    return left == 0U;
  }

  [[nodiscard]] bool reader_closed() const {
    pollfd state{.fd = writer.get(), .events = 0, .revents = 0};
    return ::poll(&state, 1, 0) == 1 && (state.revents & POLLERR) != 0;
  }
};

ImportFile open_file(const fs::path& path) {
  return {OwnedFd(::open(path.c_str(), O_RDONLY | O_CLOEXEC)), path.filename().string()};
}

std::vector<ImportFile> files(ImportFile first, ImportFile second) {
  std::vector<ImportFile> list;
  list.push_back(std::move(first));
  list.push_back(std::move(second));
  return list;
}

TEST_CASE("files chosen together hash the bundled visuals once", "[import][transfers]") {
  Library library;
  SlowFile slow;
  library.transfers->import_files(
      files({std::move(slow.reader), "slow.milk"},
            open_file(library.write("copy.milk", std::string(kMilk) + "bundled=1\n"))));
  // The frames go on while the import waits for its file.
  CHECK_FALSE(library.transfers->tick(library.director, ui::Language::English).has_value());
  CHECK(library.transfers->importing());
  REQUIRE(slow.fill_until_read());
  CHECK_FALSE(library.transfers->tick(library.director, ui::Language::English).has_value());
  // Reading it again for the second file would fail, and miss the duplicate.
  fs::remove(library.bundled);
  slow.writer = OwnedFd{};
  CHECK(library.wait_for_message() == "Added 1 visual. 1 already in library");
}

TEST_CASE("closing during an import keeps whole files and closes every descriptor",
          "[import][transfers]") {
  Library library;
  SlowFile running;
  SlowFile queued;
  std::vector<ImportFile> chosen =
      files(open_file(library.write("a.milk", kMilk)), {std::move(running.reader), "slow.milk"});
  chosen.push_back(open_file(library.write("b.milk", std::string(kMilk) + "b=1\n")));
  library.transfers->import_files(std::move(chosen));
  library.transfers->import_files(
      files({std::move(queued.reader), "next.milk"}, {OwnedFd{}, "none.milk"}));
  REQUIRE_FALSE(library.transfers->tick(library.director, ui::Language::English).has_value());
  REQUIRE(running.fill_until_read());

  library.transfers.reset(); // Returns although the running file never ends.
  CHECK(running.reader_closed());
  CHECK(queued.reader_closed());
  // The file before it is imported, and nothing else is left on disk.
  const auto imported = load_imported_presets(library.imported_dir);
  REQUIRE(imported.size() == 1U);
  CHECK(fs::file_size(imported[0].path) == kMilk.size());
  CHECK(library.files_on_disk() == 1U);
}

TEST_CASE("an import survives the director of a lost GL context", "[import][transfers]") {
  Library library;
  SlowFile slow;
  std::vector<ImportFile> chosen;
  chosen.push_back({std::move(slow.reader), "slow.milk"});
  library.transfers->import_files(std::move(chosen));
  auto old_repository = library.make_repository();
  auto old_director = std::make_unique<app::Director>(nullptr, nullptr, old_repository.get());
  REQUIRE_FALSE(library.transfers->tick(*old_director, ui::Language::English).has_value());
  REQUIRE(slow.fill_until_read());
  old_director.reset();
  old_repository.reset();
  slow.writer = OwnedFd{};
  CHECK(library.wait_for_message() == "Added 1 visual");
  CHECK(library.imported_in_catalog() == 1U);
}

TEST_CASE("closing during an import still writes the export that waits", "[export][transfers]") {
  Library library;
  const std::string id = "bundled";
  REQUIRE(library.director.like({&id, 1}));
  SlowFile slow;
  std::vector<ImportFile> chosen;
  chosen.push_back({std::move(slow.reader), "slow.milk"});
  library.transfers->import_files(std::move(chosen));
  const fs::path out = library.write("liked.zip", ""); // The picker creates it empty.
  library.transfers->export_to_fd(OwnedFd(::open(out.c_str(), O_WRONLY | O_CLOEXEC)),
                                  library.catalog());
  REQUIRE_FALSE(library.transfers->tick(library.director, ui::Language::English).has_value());
  REQUIRE(slow.fill_until_read());
  library.transfers.reset();

  const fs::path again = library.tmp.path() / "again";
  const auto result =
      adapters::preset_manifest::import_preset_paths(again, std::vector<fs::path>{out});
  CHECK(result.added == 1U);
}

#if defined(__linux__)
// A socket that poll() calls readable while read() blocks, like a stalled document provider.
struct StalledFile {
  OwnedFd reader;
  OwnedFd writer;

  StalledFile() {
    int ends[2] = {-1, -1};
    REQUIRE(::socketpair(AF_UNIX, SOCK_STREAM, 0, ends) == 0);
    reader = OwnedFd(ends[0]);
    writer = OwnedFd(ends[1]);
    const int low_water = 4096;
    REQUIRE(::setsockopt(reader.get(), SOL_SOCKET, SO_RCVLOWAT, &low_water, sizeof(low_water)) ==
            0);
    REQUIRE(::write(writer.get(), "x", 1) == 1);
    pollfd state{.fd = reader.get(), .events = POLLIN, .revents = 0};
    REQUIRE(::poll(&state, 1, 0) == 1);
  }

  [[nodiscard]] bool reader_closed(std::chrono::milliseconds within) const {
    pollfd state{.fd = writer.get(), .events = 0, .revents = 0};
    return ::poll(&state, 1, static_cast<int>(within.count())) == 1 &&
           (state.revents & POLLHUP) != 0;
  }
};

TEST_CASE("a provider that blocks a read does not hold up closing", "[import][transfers]") {
  Library library;
  StalledFile stalled;
  library.transfers->import_files(
      files(open_file(library.write("a.milk", kMilk)), {std::move(stalled.reader), "s.milk"}));
  REQUIRE_FALSE(library.transfers->tick(library.director, ui::Language::English).has_value());
  const auto deadline = std::chrono::steady_clock::now() + kDeadline;
  while (library.files_on_disk() == 0U && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  library.transfers.reset();                                        // Would hang here.
  CHECK_FALSE(stalled.reader_closed(std::chrono::milliseconds(0))); // It really was blocked.
  CHECK(load_imported_presets(library.imported_dir).size() == 1U);
  // The descriptor is closed as soon as the provider lets go.
  REQUIRE(::shutdown(stalled.writer.get(), SHUT_WR) == 0);
  CHECK(stalled.reader_closed(kDeadline));
}
#endif

TEST_CASE("a provider that blocks a write does not hold up closing", "[export][transfers]") {
  Library library;
  // Incompressible, and more than a pipe holds.
  std::string big(kMilk);
  std::uint32_t noise = 1;
  while (big.size() < std::size_t{400} * 1024U) {
    noise = noise * 1664525U + 1013904223U;
    big.push_back(static_cast<char>('!' + (noise >> 24U) % 90U));
  }
  const std::vector<core::PresetMetadata> liked{{.id = "big",
                                                 .name = "Big",
                                                 .path = library.write("big.milk", big).string(),
                                                 .favorite = true}};
  int ends[2] = {-1, -1};
  REQUIRE(::pipe(ends) == 0);
  const OwnedFd reader(ends[0]);
  library.transfers->export_to_fd(OwnedFd(ends[1]), liked);
  library.transfers.reset(); // Would hang here.

  std::string zip;
  std::vector<char> block(65536);
  for (ssize_t n = 0; (n = ::read(reader.get(), block.data(), block.size())) > 0;) {
    zip.append(block.data(), static_cast<std::size_t>(n));
  }
  const auto result = adapters::preset_manifest::import_preset_paths(
      library.imported_dir, std::vector<fs::path>{library.write("read.zip", zip)});
  CHECK(result.added == 1U); // The whole archive arrived afterwards.
}

TEST_CASE("closing during an export finishes the file and closes it", "[export][transfers]") {
  Library library;
  const std::string id = "bundled";
  REQUIRE(library.director.like({&id, 1}));
  const fs::path out = library.tmp.path() / "liked.zip";
  library.transfers->export_to_fd(
      OwnedFd(::open(out.c_str(), O_CREAT | O_WRONLY | O_CLOEXEC, 0600)), library.catalog());
  REQUIRE_FALSE(library.transfers->tick(library.director, ui::Language::English).has_value());
  library.transfers.reset();

  library.transfers.emplace(library.tmp.path() / "other", library.keeper, std::vector<fs::path>{});
  app::Director empty(nullptr, nullptr, nullptr);
  library.transfers->import_paths({out});
  CHECK(library.wait_for_message(empty) == "Added 1 visual");
}
#endif

} // namespace
} // namespace spectrae
