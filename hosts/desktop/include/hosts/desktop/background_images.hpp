#pragma once

#include "ui/i_image_provider.hpp"

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <list>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace spectrae::hosts::desktop {

// Decodes a JPEG or PNG file. nullopt for anything else and for images with a side above 2048.
[[nodiscard]] std::optional<ui::RgbaImage> decode_image(std::span<const std::uint8_t> file);

// Produces the image of a key, or nullopt when there is none. Runs on the loading thread.
using ImageSource = std::function<std::optional<ui::RgbaImage>(const std::string& key)>;

// Keys are paths relative to `directory`, as in a preset manifest.
[[nodiscard]] ImageSource image_files_in(std::filesystem::path directory);
// Searches `directories` in order, returning the first matching image.
[[nodiscard]] ImageSource image_files_in(std::vector<std::filesystem::path> directories);

// An IImageProvider that reads and decodes on its own thread, so the render thread never waits: an
// image is missing until it is ready. What was asked for last loads first, so while a list
// scrolls, the cards on screen come before those already gone. Keeps the images used last, up to
// `max_bytes`; renderers with their own textures need each one only once.
class BackgroundImages final : public ui::IImageProvider {
public:
  static constexpr std::size_t kDefaultMaxBytes = std::size_t{12} * 1024U * 1024U;
  static constexpr std::size_t kMaxWaiting = 64; // Older requests are dropped, not refused.

  explicit BackgroundImages(ImageSource source, std::size_t max_bytes = kDefaultMaxBytes);
  ~BackgroundImages() override;
  BackgroundImages(const BackgroundImages&) = delete;
  BackgroundImages& operator=(const BackgroundImages&) = delete;

  [[nodiscard]] const ui::RgbaImage* find_image(std::string_view key) override;
  // Clears a cached or previously-failed key so the next find_image() reloads it from disk
  // (e.g. after a first-play thumbnail is captured for an imported preset).
  void invalidate(std::string_view key);
  // Images find_image() has taken over from the decoder thread so far.
  [[nodiscard]] std::uint64_t decoded() const {
    return decoded_;
  }

private:
  using Loaded = std::pair<std::string, std::optional<ui::RgbaImage>>;

  void run();
  void collect();

  ImageSource source_;
  std::size_t max_bytes_;

  // Render thread only.
  std::list<std::pair<std::string, ui::RgbaImage>> images_; // Last used first.
  std::map<std::string, decltype(images_)::iterator, std::less<>> index_;
  std::set<std::string, std::less<>> broken_;
  std::size_t bytes_ = 0;
  std::uint64_t decoded_ = 0;

  std::mutex mutex_;
  std::condition_variable wake_;
  std::vector<std::string> waiting_; // Asked for last at the back.
  std::string loading_;
  std::vector<Loaded> loaded_;
  bool stop_ = false;
  std::thread thread_; // Last: it uses everything above.
};

} // namespace spectrae::hosts::desktop
