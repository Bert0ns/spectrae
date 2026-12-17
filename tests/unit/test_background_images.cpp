#include "hosts/desktop/background_images.hpp"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace spectrae {
namespace {

using hosts::desktop::BackgroundImages;
using ui::RgbaImage;

RgbaImage tile(std::uint8_t value) {
  return {.width = 2, .height = 2, .rgba = std::vector<std::uint8_t>(16, value)};
}

// Asks for `key` until it is there.
const RgbaImage* wait_for(BackgroundImages& images, const std::string& key) {
  for (int i = 0; i < 5000; ++i) {
    if (const RgbaImage* image = images.find_image(key)) {
      return image;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  return nullptr;
}

// A source that holds every load until released, and records the order of the loads.
struct Gate {
  std::mutex mutex;
  std::condition_variable changed;
  bool open = false;
  std::vector<std::string> loads;

  std::optional<RgbaImage> load(const std::string& key) {
    std::unique_lock lock(mutex);
    loads.push_back(key);
    changed.notify_all();
    changed.wait(lock, [this] { return open; });
    return tile(1);
  }
  // Waits until that many loads have started and returns their keys.
  std::vector<std::string> wait_for_loads(std::size_t count) {
    std::unique_lock lock(mutex);
    changed.wait_for(lock, std::chrono::seconds(5), [&] { return loads.size() >= count; });
    return loads;
  }
  void release() {
    const std::lock_guard lock(mutex);
    open = true;
    changed.notify_all();
  }
};

TEST_CASE("Pack thumbnails decode to RGBA", "[images]") {
  const std::filesystem::path pack = std::filesystem::path(SPECTRAE_PACK_MANIFEST).parent_path();
  std::string key;
  for (const auto& entry : std::filesystem::directory_iterator(pack / "thumbnails")) {
    key = "thumbnails/" + entry.path().filename().string();
  }
  REQUIRE_FALSE(key.empty());
  BackgroundImages images(hosts::desktop::image_files_in(pack));
  const RgbaImage* image = wait_for(images, key);
  REQUIRE(image != nullptr);
  CHECK(image->width == 400U);
  CHECK(image->height == 225U);
  CHECK(image->rgba.size() == 400U * 225U * 4U);
  CHECK(image->rgba[3] == 255U);
}

TEST_CASE("Broken and missing files are no image", "[images]") {
  CHECK_FALSE(hosts::desktop::decode_image({}).has_value());
  const std::vector<std::uint8_t> junk(100, 7);
  CHECK_FALSE(hosts::desktop::decode_image(junk).has_value());
  CHECK_FALSE(hosts::desktop::image_files_in("no/such/directory")("x.jpg").has_value());

  std::atomic<int> loads = 0;
  BackgroundImages images([&loads](const std::string& key) -> std::optional<RgbaImage> {
    if (key.ends_with("good")) {
      return tile(9);
    }
    ++loads;
    if (key == "throws") {
      throw std::runtime_error("no memory");
    }
    return std::nullopt;
  });
  for (const char* key : {"", "absent", "throws", "absent", "throws"}) {
    CHECK(images.find_image(key) == nullptr);
  }
  REQUIRE(wait_for(images, "good") != nullptr);
  for (int i = 0; i < 5000 && loads < 2; ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  for (const char* key : {"absent", "throws"}) {
    CHECK(images.find_image(key) == nullptr);
  }
  REQUIRE(wait_for(images, "another good") != nullptr); // Loaded after anything asked for above.
  CHECK(loads == 2);                                    // Each is tried once.
}

TEST_CASE("Asking for an image never waits, and the latest request loads first", "[images]") {
  Gate gate;
  BackgroundImages images([&gate](const std::string& key) { return gate.load(key); });
  CHECK(images.find_image("a") == nullptr);
  gate.wait_for_loads(1);
  for (const char* key : {"b", "c", "d", "b", "a"}) { // "a" is loading already.
    CHECK(images.find_image(key) == nullptr);
  }
  gate.release();
  CHECK(gate.wait_for_loads(4) == std::vector<std::string>{"a", "b", "d", "c"});
}

TEST_CASE("Old requests give way to new ones", "[images]") {
  Gate gate;
  BackgroundImages images([&gate](const std::string& key) { return gate.load(key); });
  CHECK(images.find_image("first") == nullptr);
  gate.wait_for_loads(1);
  for (std::size_t i = 0; i < BackgroundImages::kMaxWaiting + 10U; ++i) {
    CHECK(images.find_image(std::to_string(i)) == nullptr);
  }
  gate.release();
  const std::vector<std::string> loads = gate.wait_for_loads(BackgroundImages::kMaxWaiting + 1U);
  CHECK(loads.size() == BackgroundImages::kMaxWaiting + 1U);
  CHECK(loads.back() == "10"); // 0 to 9 were dropped.
}

TEST_CASE("Decoded images stay within their limit", "[images]") {
  std::mutex mutex;
  std::vector<std::string> loads;
  BackgroundImages images(
      [&](const std::string& key) {
        const std::lock_guard lock(mutex);
        loads.push_back(key);
        return tile(static_cast<std::uint8_t>(key[0]));
      },
      32); // Two tiles.
  REQUIRE(wait_for(images, "a") != nullptr);
  REQUIRE(wait_for(images, "b") != nullptr);
  REQUIRE(wait_for(images, "a") != nullptr); // "b" is the older one now.
  REQUIRE(wait_for(images, "c") != nullptr);
  REQUIRE(images.find_image("a") != nullptr);
  CHECK(images.find_image("a")->rgba[0] == 'a');
  CHECK(images.find_image("b") == nullptr);
  REQUIRE(wait_for(images, "b") != nullptr);
  const std::lock_guard lock(mutex);
  CHECK(loads == std::vector<std::string>{"a", "b", "c", "b"});
}

TEST_CASE("Destroying the provider drops what is still waiting", "[images]") {
  Gate gate;
  std::optional<BackgroundImages> images(
      std::in_place, [&gate](const std::string& key) { return gate.load(key); });
  CHECK(images->find_image("a") == nullptr);
  CHECK(images->find_image("b") == nullptr);
  gate.wait_for_loads(1);
  gate.release();
  images.reset();
  CHECK(gate.loads.size() <= 2U);
}

} // namespace
} // namespace spectrae
