#include "hosts/desktop/background_images.hpp"

#include <algorithm>
#include <exception>
#include <fstream>
#include <iterator>
#include <memory>

#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_NO_FAILURE_STRINGS
#define STBI_MAX_DIMENSIONS 2048
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

namespace spectrae::hosts::desktop {

std::optional<ui::RgbaImage> decode_image(std::span<const std::uint8_t> file) {
  constexpr std::size_t kMaxFileBytes = std::size_t{64} * 1024U * 1024U;
  if (file.empty() || file.size() > kMaxFileBytes) {
    return std::nullopt;
  }
  int width = 0;
  int height = 0;
  int channels = 0;
  const std::unique_ptr<stbi_uc, void (*)(void*)> pixels(
      stbi_load_from_memory(file.data(), static_cast<int>(file.size()), &width, &height, &channels,
                            4),
      stbi_image_free);
  if (pixels == nullptr || width <= 0 || height <= 0) {
    return std::nullopt;
  }
  ui::RgbaImage image{.width = static_cast<std::uint32_t>(width),
                      .height = static_cast<std::uint32_t>(height),
                      .rgba = {}};
  image.rgba.assign(pixels.get(), pixels.get() + std::size_t{image.width} * image.height * 4U);
  return image;
}

ImageSource image_files_in(std::filesystem::path directory) {
  return image_files_in(std::vector<std::filesystem::path>{std::move(directory)});
}

ImageSource image_files_in(std::vector<std::filesystem::path> directories) {
  return [directories =
              std::move(directories)](const std::string& key) -> std::optional<ui::RgbaImage> {
    const std::filesystem::path rel(std::u8string(key.begin(), key.end()));
    for (const std::filesystem::path& dir : directories) {
      if (dir.empty()) {
        continue;
      }
      std::ifstream in(dir / rel, std::ios::binary);
      if (!in) {
        continue;
      }
      const std::vector<char> bytes((std::istreambuf_iterator<char>(in)),
                                    std::istreambuf_iterator<char>());
      if (auto decoded =
              decode_image({reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size()})) {
        return decoded;
      }
    }
    return std::nullopt;
  };
}

BackgroundImages::BackgroundImages(ImageSource source, std::size_t max_bytes)
    : source_(std::move(source)), max_bytes_(max_bytes), thread_([this] { run(); }) {}

BackgroundImages::~BackgroundImages() {
  {
    const std::lock_guard lock(mutex_);
    stop_ = true;
  }
  wake_.notify_one();
  thread_.join();
}

const ui::RgbaImage* BackgroundImages::find_image(std::string_view key) {
  collect();
  if (const auto it = index_.find(key); it != index_.end()) {
    images_.splice(images_.begin(), images_, it->second);
    return &it->second->second;
  }
  if (key.empty() || broken_.contains(key)) {
    return nullptr;
  }
  {
    const std::lock_guard lock(mutex_);
    if (loading_ == key || std::any_of(loaded_.begin(), loaded_.end(),
                                       [&](const Loaded& done) { return done.first == key; })) {
      return nullptr;
    }
    if (const auto it = std::find(waiting_.begin(), waiting_.end(), key); it != waiting_.end()) {
      std::rotate(it, it + 1, waiting_.end());
      return nullptr;
    }
    if (waiting_.size() >= kMaxWaiting) {
      waiting_.erase(waiting_.begin());
    }
    waiting_.emplace_back(key);
  }
  wake_.notify_one();
  return nullptr;
}

void BackgroundImages::invalidate(std::string_view key) {
  if (key.empty()) {
    return;
  }
  collect();
  if (const auto it = broken_.find(key); it != broken_.end()) {
    broken_.erase(it);
  }
  if (const auto it = index_.find(key); it != index_.end()) {
    bytes_ -= it->second->second.rgba.size();
    images_.erase(it->second);
    index_.erase(it);
  }
}

// Takes over what the loading thread finished and drops the images used longest ago. The newest one
// always stays, even when it is larger than the limit by itself.
void BackgroundImages::collect() {
  std::vector<Loaded> loaded;
  {
    const std::lock_guard lock(mutex_);
    loaded.swap(loaded_);
  }
  for (auto& [key, image] : loaded) {
    if (!image.has_value()) {
      broken_.insert(std::move(key));
      continue;
    }
    ++decoded_;
    bytes_ += image->rgba.size();
    images_.emplace_front(std::move(key), std::move(*image));
    index_.emplace(images_.front().first, images_.begin());
  }
  while (bytes_ > max_bytes_ && images_.size() > 1U) {
    bytes_ -= images_.back().second.rgba.size();
    index_.erase(images_.back().first);
    images_.pop_back();
  }
}

void BackgroundImages::run() {
  std::unique_lock lock(mutex_);
  while (true) {
    wake_.wait(lock, [this] { return stop_ || !waiting_.empty(); });
    if (stop_) {
      return;
    }
    loading_ = std::move(waiting_.back());
    waiting_.pop_back();
    const std::string key = loading_;
    lock.unlock();
    std::optional<ui::RgbaImage> image;
    try {
      image = source_(key);
    } catch (const std::exception&) {
      image.reset(); // Out of memory, say: the card keeps its placeholder.
    }
    lock.lock();
    loaded_.emplace_back(key, std::move(image));
    loading_.clear();
  }
}

} // namespace spectrae::hosts::desktop
