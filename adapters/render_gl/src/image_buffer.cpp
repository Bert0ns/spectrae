#include "adapters/render_gl/image_buffer.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdlib>
#include <fstream>
#include <span>
#include <stdexcept>
#include <string_view>

namespace spectrae::adapters::render_gl {
namespace {

constexpr std::size_t kChannels = 4;
constexpr std::size_t kMaxStoredBlock = 65535;

std::size_t pixel_count(const ImageBuffer& image) {
  return std::size_t{image.width} * image.height;
}

constexpr std::array<std::uint32_t, 256> make_crc_table() {
  std::array<std::uint32_t, 256> table{};
  for (std::uint32_t n = 0; n < 256; ++n) {
    std::uint32_t c = n;
    for (int k = 0; k < 8; ++k) {
      c = (c & 1U) != 0 ? 0xEDB88320U ^ (c >> 1U) : c >> 1U;
    }
    table[n] = c;
  }
  return table;
}

constexpr std::array<std::uint32_t, 256> kCrcTable = make_crc_table();

std::uint32_t crc32(std::span<const std::uint8_t> bytes) {
  std::uint32_t crc = 0xFFFFFFFFU;
  for (const std::uint8_t byte : bytes) {
    crc = kCrcTable[(crc ^ byte) & 0xFFU] ^ (crc >> 8U);
  }
  return crc ^ 0xFFFFFFFFU;
}

void put_be32(std::vector<std::uint8_t>& out, std::uint32_t value) {
  out.insert(out.end(),
             {static_cast<std::uint8_t>(value >> 24U), static_cast<std::uint8_t>(value >> 16U),
              static_cast<std::uint8_t>(value >> 8U), static_cast<std::uint8_t>(value)});
}

void put_chunk(std::vector<std::uint8_t>& out, std::string_view type,
               std::span<const std::uint8_t> data) {
  put_be32(out, static_cast<std::uint32_t>(data.size()));
  const std::size_t type_start = out.size();
  out.insert(out.end(), type.begin(), type.end());
  out.insert(out.end(), data.begin(), data.end());
  put_be32(out, crc32(std::span(out).subspan(type_start)));
}

// Wraps raw bytes in a zlib stream of stored DEFLATE blocks.
std::vector<std::uint8_t> zlib_stored(std::span<const std::uint8_t> raw) {
  std::vector<std::uint8_t> out{0x78, 0x01}; // Deflate, 32 KiB window, no dictionary.
  std::size_t pos = 0;
  do {
    const std::size_t len = std::min(kMaxStoredBlock, raw.size() - pos);
    const bool final_block = pos + len == raw.size();
    const auto len16 = static_cast<std::uint16_t>(len);
    const auto nlen16 = static_cast<std::uint16_t>(~len16);
    out.insert(out.end(),
               {static_cast<std::uint8_t>(final_block ? 1 : 0),
                static_cast<std::uint8_t>(len16 & 0xFFU), static_cast<std::uint8_t>(len16 >> 8U),
                static_cast<std::uint8_t>(nlen16 & 0xFFU),
                static_cast<std::uint8_t>(nlen16 >> 8U)});
    out.insert(out.end(), raw.begin() + static_cast<std::ptrdiff_t>(pos),
               raw.begin() + static_cast<std::ptrdiff_t>(pos + len));
    pos += len;
  } while (pos < raw.size());

  std::uint32_t a = 1;
  std::uint32_t b = 0;
  for (const std::uint8_t byte : raw) {
    a = (a + byte) % 65521U;
    b = (b + a) % 65521U;
  }
  put_be32(out, (b << 16U) | a);
  return out;
}

} // namespace

double ImageBuffer::mean_luminance() const {
  const std::size_t count = pixel_count(*this);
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
  for (std::size_t i = 0; i < pixel_count(*this); ++i) {
    const std::uint8_t* px = &rgba[i * kChannels];
    if (px[0] != 0 || px[1] != 0 || px[2] != 0) {
      return false;
    }
  }
  return true;
}

bool ImageBuffer::has_nonzero_variance() const {
  for (std::size_t i = 1; i < pixel_count(*this); ++i) {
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
  const std::size_t count = pixel_count(a);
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
  const std::size_t count = pixel_count(image);
  if (count == 0 || image.rgba.size() != count * kChannels) {
    throw std::invalid_argument("encode_png: empty image or rgba size mismatch");
  }

  const std::size_t row_bytes = std::size_t{image.width} * kChannels;
  std::vector<std::uint8_t> raw;
  raw.reserve(image.height * (row_bytes + 1));
  for (std::size_t y = 0; y < image.height; ++y) {
    raw.push_back(0); // Filter type None.
    const auto row = image.rgba.begin() + static_cast<std::ptrdiff_t>(y * row_bytes);
    raw.insert(raw.end(), row, row + static_cast<std::ptrdiff_t>(row_bytes));
  }

  std::vector<std::uint8_t> ihdr;
  put_be32(ihdr, image.width);
  put_be32(ihdr, image.height);
  ihdr.insert(ihdr.end(), {8, 6, 0, 0, 0}); // 8-bit RGBA, deflate, no filter, no interlace.

  std::vector<std::uint8_t> png{0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
  put_chunk(png, "IHDR", ihdr);
  put_chunk(png, "IDAT", zlib_stored(raw));
  put_chunk(png, "IEND", {});
  return png;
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
