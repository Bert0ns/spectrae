#include "hosts/desktop/pending_dialogs.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <filesystem>
#include <optional>
#include <thread>
#include <vector>

namespace spectrae {
namespace {

using hosts::desktop::PendingDialogs;
using Callback = void (*)(void*, const char* const*, int);

constexpr std::array<Callback, 2> kCallbacks = {&PendingDialogs::on_import_chosen,
                                                &PendingDialogs::on_export_chosen};
constexpr std::array<const char*, 3> kTwoFiles = {"a.milk", "pack.zip", nullptr};
constexpr std::array<const char*, 1> kCancelled = {nullptr};

} // namespace

TEST_CASE("Files chosen in a dialog are taken once", "[desktop][dialogs]") {
  PendingDialogs dialogs;
  PendingDialogs::on_import_chosen(dialogs.new_request(), kTwoFiles.data(), 0);
  CHECK_FALSE(dialogs.take_export().has_value());
  CHECK(dialogs.take_imports() == std::vector<std::filesystem::path>{"a.milk", "pack.zip"});
  CHECK(dialogs.take_imports().empty());

  constexpr std::array<const char*, 2> liked = {"liked.zip", nullptr};
  PendingDialogs::on_export_chosen(dialogs.new_request(), liked.data(), 0);
  CHECK(dialogs.take_imports().empty());
  CHECK(dialogs.take_export() == std::filesystem::path("liked.zip"));
  CHECK_FALSE(dialogs.take_export().has_value());
}

TEST_CASE("A cancelled or failed dialog chooses nothing", "[desktop][dialogs]") {
  PendingDialogs dialogs;
  constexpr std::array<const char*, 2> empty_name = {"", nullptr};
  for (const Callback callback : kCallbacks) {
    for (const char* const* files :
         {static_cast<const char* const*>(nullptr), kCancelled.data(), empty_name.data()}) {
      callback(dialogs.new_request(), files, -1);
    }
  }
  CHECK(dialogs.take_imports().empty());
  CHECK_FALSE(dialogs.take_export().has_value());
}

// The linux-asan build finds a use after free or a leak in the next three, linux-tsan a race.
TEST_CASE("Closing the window frees a dialog that never answers", "[desktop][dialogs]") {
  PendingDialogs dialogs;
  CHECK(dialogs.new_request() != dialogs.new_request());
}

TEST_CASE("A dialog may answer after the window closed", "[desktop][dialogs]") {
  for (const Callback callback : kCallbacks) {
    for (const char* const* files :
         {static_cast<const char* const*>(nullptr), kCancelled.data(), kTwoFiles.data()}) {
      std::optional<PendingDialogs> dialogs(std::in_place);
      void* const request = dialogs->new_request();
      dialogs.reset();
      PendingDialogs next_window;
      callback(request, files, -1);
      CHECK(next_window.take_imports().empty());
      CHECK_FALSE(next_window.take_export().has_value());
    }
  }
}

TEST_CASE("A dialog may answer from another thread while the window closes", "[desktop][dialogs]") {
  for (const Callback callback : kCallbacks) {
    std::optional<PendingDialogs> dialogs(std::in_place);
    std::thread answer(callback, dialogs->new_request(), kTwoFiles.data(), 0);
    (void)dialogs->take_imports();
    (void)dialogs->take_export();
    dialogs.reset();
    answer.join();
  }
}

} // namespace spectrae
