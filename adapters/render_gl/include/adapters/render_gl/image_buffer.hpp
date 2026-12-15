#pragma once

#include <cstdint>
#include <filesystem>
#include <vector>

namespace spectrae::adapters::render_gl {

// A frame read back from the GPU: tightly packed RGBA8, top row first.
struct ImageBuffer {
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::vector<std::uint8_t> rgba;

  // Mean Rec. 709 luma of the RGB channels, in [0, 1]. Alpha is ignored.
  // Throws std::invalid_argument if dimensions overflow or rgba.size() != width * height * 4.
  [[nodiscard]] double mean_luminance() const;
  [[nodiscard]] bool is_all_black() const;
  // True if any pixel's RGB differs from the first pixel's (the frame is not a flat fill).
  [[nodiscard]] bool has_nonzero_variance() const;
};

// Mean absolute RGB difference in [0, 1]. Throws std::invalid_argument if the sizes differ,
// dimensions overflow, or rgba.size() != width * height * 4.
[[nodiscard]] double mean_abs_diff(const ImageBuffer& a, const ImageBuffer& b);

// Encodes an 8-bit RGBA PNG with uncompressed (stored) DEFLATE blocks. Throws
// std::invalid_argument if the image is empty, dimensions overflow PNG limits, or
// rgba.size() != width * height * 4.
[[nodiscard]] std::vector<std::uint8_t> encode_png(const ImageBuffer& image);

// Returns false if the file cannot be written.
bool write_png_file(const std::filesystem::path& path, const ImageBuffer& image);

} // namespace spectrae::adapters::render_gl
