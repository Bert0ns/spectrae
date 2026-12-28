#include "adapters/render_gl/image_buffer.hpp"

#include <miniz.h>

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <memory>
#include <new>
#include <optional>
#include <stdexcept>
#include <string>

namespace spectrae::adapters::render_gl {
namespace {

constexpr std::size_t kChannels = 4;
constexpr std::uint32_t kMaxPngSide = 65535; // miniz writes 16 bits of the width and height.
constexpr std::uint64_t kMaxPngChunkBytes = 0x7FFFFFFFULL;

std::optional<std::size_t> checked_rgba_size(std::uint32_t width, std::uint32_t height) {
  if (width == 0 || height == 0) {
    return std::size_t{0};
  }
  const std::uint64_t pixels = std::uint64_t{width} * std::uint64_t{height};
  const std::uint64_t bytes = pixels * std::uint64_t{kChannels};
  const std::uint64_t max_allowed =
      std::min<std::uint64_t>(std::numeric_limits<std::size_t>::max(), kMaxPngChunkBytes);
  if (pixels > max_allowed / kChannels || bytes > max_allowed) {
    return std::nullopt;
  }
  return static_cast<std::size_t>(bytes);
}

std::size_t validated_pixel_count(const ImageBuffer& image, const char* caller) {
  const std::optional<std::size_t> expected = checked_rgba_size(image.width, image.height);
  if (!expected || image.rgba.size() != *expected) {
    throw std::invalid_argument(std::string(caller) + ": invalid dimensions or rgba size mismatch");
  }
  return *expected / kChannels;
}

} // namespace

double ImageBuffer::mean_luminance() const {
  const std::size_t count = validated_pixel_count(*this, "mean_luminance");
  if (count == 0) {
    return 0.0;
  }
  double sum = 0.0;
  for (std::size_t i = 0; i < count; ++i) {
    const std::uint8_t* px = &rgba[i * kChannels];
    sum += 0.2126 * px[0] + 0.7152 * px[1] + 0.0722 * px[2];
  }
  return sum / (255.0 * static_cast<double>(count));
}

bool ImageBuffer::is_all_black() const {
  const std::size_t count = validated_pixel_count(*this, "is_all_black");
  for (std::size_t i = 0; i < count; ++i) {
    const std::uint8_t* px = &rgba[i * kChannels];
    if (px[0] != 0 || px[1] != 0 || px[2] != 0) {
      return false;
    }
  }
  return true;
}

bool ImageBuffer::has_nonzero_variance() const {
  const std::size_t count = validated_pixel_count(*this, "has_nonzero_variance");
  for (std::size_t i = 1; i < count; ++i) {
    const std::uint8_t* px = &rgba[i * kChannels];
    if (px[0] != rgba[0] || px[1] != rgba[1] || px[2] != rgba[2]) {
      return true;
    }
  }
  return false;
}

double mean_abs_diff(const ImageBuffer& a, const ImageBuffer& b) {
  if (a.width != b.width || a.height != b.height) {
    throw std::invalid_argument("mean_abs_diff: image sizes differ");
  }
  const std::size_t count = validated_pixel_count(a, "mean_abs_diff");
  (void)validated_pixel_count(b, "mean_abs_diff");
  if (count == 0) {
    return 0.0;
  }
  std::uint64_t sum = 0;
  for (std::size_t i = 0; i < count * kChannels; ++i) {
    if (i % kChannels != 3) {
      sum += static_cast<std::uint64_t>(std::abs(int{a.rgba[i]} - int{b.rgba[i]}));
    }
  }
  return static_cast<double>(sum) / (255.0 * 3.0 * static_cast<double>(count));
}

std::vector<std::uint8_t> encode_png(const ImageBuffer& image) {
  const std::size_t count = validated_pixel_count(image, "encode_png");
  if (count == 0) {
    throw std::invalid_argument("encode_png: empty image");
  }
  // Every row has one more byte, its filter type, and miniz counts the bytes in an int.
  constexpr std::uint64_t kHeaderBytes = 57;
  const std::uint64_t raw_bytes = std::uint64_t{count} * kChannels + image.height + kHeaderBytes;
  if (image.width > kMaxPngSide || image.height > kMaxPngSide || raw_bytes > kMaxPngChunkBytes) {
    throw std::invalid_argument("encode_png: image exceeds the encoder's limits");
  }
  // The fastest level: these are pictures to look at once, and higher levels save little.
  constexpr mz_uint kLevel = 1;
  std::size_t size = 0;
  const std::unique_ptr<void, decltype(&mz_free)> png(
      tdefl_write_image_to_png_file_in_memory_ex(
          image.rgba.data(), static_cast<int>(image.width), static_cast<int>(image.height),
          static_cast<int>(kChannels), &size, kLevel, MZ_FALSE),
      &mz_free);
  if (png == nullptr) {
    throw std::bad_alloc();
  }
  const auto* bytes = static_cast<const std::uint8_t*>(png.get());
  return {bytes, bytes + size};
}

bool write_png_file(const std::filesystem::path& path, const ImageBuffer& image) {
  const std::vector<std::uint8_t> png = encode_png(image);
  std::ofstream file(path, std::ios::binary);
  if (!file) {
    return false;
  }
  file.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
  return static_cast<bool>(file);
}

} // namespace spectrae::adapters::render_gl
