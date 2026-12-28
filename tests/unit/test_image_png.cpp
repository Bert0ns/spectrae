#include "adapters/render_gl/image_buffer.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <miniz.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace spectrae {
namespace {

using adapters::render_gl::ImageBuffer;

ImageBuffer solid(std::uint32_t width, std::uint32_t height, std::uint8_t r, std::uint8_t g,
                  std::uint8_t b) {
  ImageBuffer img{width, height, {}};
  for (std::uint32_t i = 0; i < width * height; ++i) {
    img.rgba.insert(img.rgba.end(), {r, g, b, 255});
  }
  return img;
}

std::uint32_t read_be32(std::span<const std::uint8_t> bytes, std::size_t offset) {
  return (std::uint32_t{bytes[offset]} << 24U) | (std::uint32_t{bytes[offset + 1]} << 16U) |
         (std::uint32_t{bytes[offset + 2]} << 8U) | std::uint32_t{bytes[offset + 3]};
}

// Bitwise CRC-32, independent of the table-driven encoder under test.
std::uint32_t reference_crc32(std::span<const std::uint8_t> bytes) {
  std::uint32_t crc = 0xFFFFFFFFU;
  for (const std::uint8_t byte : bytes) {
    crc ^= byte;
    for (int bit = 0; bit < 8; ++bit) {
      crc = (crc >> 1U) ^ (0xEDB88320U & (0U - (crc & 1U)));
    }
  }
  return crc ^ 0xFFFFFFFFU;
}

struct Chunk {
  std::string type;
  std::vector<std::uint8_t> data;
};

// Splits a PNG into chunks, checking the signature and every chunk CRC along the way.
std::vector<Chunk> parse_chunks(std::span<const std::uint8_t> png) {
  const std::vector<std::uint8_t> signature{0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
  REQUIRE(png.size() >= signature.size());
  REQUIRE(std::vector<std::uint8_t>(png.begin(), png.begin() + 8) == signature);
  std::vector<Chunk> chunks;
  std::size_t pos = 8;
  while (pos < png.size()) {
    REQUIRE(pos + 12 <= png.size());
    const std::uint32_t length = read_be32(png, pos);
    REQUIRE(pos + 12 + length <= png.size());
    const auto type_and_data = png.subspan(pos + 4, 4 + std::size_t{length});
    REQUIRE(read_be32(png, pos + 8 + length) == reference_crc32(type_and_data));
    chunks.push_back({std::string(type_and_data.begin(), type_and_data.begin() + 4),
                      {type_and_data.begin() + 4, type_and_data.end()}});
    pos += 12 + std::size_t{length};
  }
  return chunks;
}

// Inflates a zlib stream of exactly `size` bytes; miniz checks its Adler-32.
std::vector<std::uint8_t> inflate(std::span<const std::uint8_t> zlib, std::size_t size) {
  std::vector<std::uint8_t> out(size);
  auto written = static_cast<mz_ulong>(out.size());
  REQUIRE(mz_uncompress(out.data(), &written, zlib.data(), static_cast<mz_ulong>(zlib.size())) ==
          MZ_OK);
  REQUIRE(written == size);
  return out;
}

std::vector<std::uint8_t> image_data(std::span<const std::uint8_t> png) {
  std::vector<std::uint8_t> zlib;
  for (const Chunk& chunk : parse_chunks(png)) {
    if (chunk.type == "IDAT") {
      zlib.insert(zlib.end(), chunk.data.begin(), chunk.data.end());
    }
  }
  return zlib;
}

// Each row is a filter byte (0 = None) followed by the RGBA pixels, top row first.
std::vector<std::uint8_t> unfiltered_rows(const ImageBuffer& img) {
  std::vector<std::uint8_t> rows;
  const auto row_bytes = static_cast<std::ptrdiff_t>(img.width) * 4;
  for (std::uint32_t y = 0; y < img.height; ++y) {
    rows.push_back(0);
    const auto row = img.rgba.begin() + static_cast<std::ptrdiff_t>(y) * row_bytes;
    rows.insert(rows.end(), row, row + row_bytes);
  }
  return rows;
}

TEST_CASE("ImageBuffer metrics", "[render][image]") {
  const ImageBuffer black = solid(4, 3, 0, 0, 0);
  const ImageBuffer white = solid(4, 3, 255, 255, 255);

  CHECK(black.is_all_black());
  CHECK_FALSE(black.has_nonzero_variance());
  CHECK(black.mean_luminance() == Catch::Approx(0.0));
  CHECK(white.mean_luminance() == Catch::Approx(1.0));
  CHECK_FALSE(white.is_all_black());
  CHECK(mean_abs_diff(black, white) == Catch::Approx(1.0));
  CHECK(mean_abs_diff(white, white) == Catch::Approx(0.0));

  ImageBuffer one_red = black;
  one_red.rgba[0] = 255;
  CHECK_FALSE(one_red.is_all_black());
  CHECK(one_red.has_nonzero_variance());
  // Rec. 709 luma of pure red is 0.2126, spread over 12 pixels.
  CHECK(one_red.mean_luminance() == Catch::Approx(0.2126 / 12.0));

  // Alpha never counts as signal.
  ImageBuffer transparent = black;
  transparent.rgba[3] = 0;
  CHECK(transparent.is_all_black());
  CHECK(mean_abs_diff(black, transparent) == Catch::Approx(0.0));

  CHECK_THROWS_AS(mean_abs_diff(black, solid(3, 4, 0, 0, 0)), std::invalid_argument);
}

TEST_CASE("ImageBuffer metrics and encode_png reject mismatched sizes and overflow dimensions",
          "[render][image][png]") {
  const ImageBuffer mismatched{2, 2, {0, 0, 0, 255}};
  CHECK_THROWS_AS(mismatched.mean_luminance(), std::invalid_argument);
  CHECK_THROWS_AS(mismatched.is_all_black(), std::invalid_argument);
  CHECK_THROWS_AS(mismatched.has_nonzero_variance(), std::invalid_argument);
  CHECK_THROWS_AS(mean_abs_diff(mismatched, solid(2, 2, 0, 0, 0)), std::invalid_argument);
  CHECK_THROWS_AS(mean_abs_diff(mismatched, mismatched), std::invalid_argument);
  CHECK_THROWS_AS(adapters::render_gl::encode_png(mismatched), std::invalid_argument);

  const ImageBuffer overflow32{65536, 65536, {}};
  CHECK_THROWS_AS(overflow32.mean_luminance(), std::invalid_argument);
  CHECK_THROWS_AS(overflow32.is_all_black(), std::invalid_argument);
  CHECK_THROWS_AS(overflow32.has_nonzero_variance(), std::invalid_argument);
  CHECK_THROWS_AS(mean_abs_diff(overflow32, overflow32), std::invalid_argument);
  CHECK_THROWS_AS(adapters::render_gl::encode_png(overflow32), std::invalid_argument);

  const ImageBuffer over_png_limit{23171, 23170, {}};
  CHECK_THROWS_AS(adapters::render_gl::encode_png(over_png_limit), std::invalid_argument);

  const ImageBuffer overflow64{0xFFFFFFFFU, 0xFFFFFFFFU, {}};
  CHECK_THROWS_AS(overflow64.mean_luminance(), std::invalid_argument);
  CHECK_THROWS_AS(adapters::render_gl::encode_png(overflow64), std::invalid_argument);
}

TEST_CASE("encode_png writes a valid RGBA8 PNG", "[render][image][png]") {
  ImageBuffer img = solid(3, 2, 10, 20, 30);
  img.rgba[0] = 200;                 // Top-left red.
  img.rgba[(1 * 3 + 2) * 4 + 3] = 7; // Bottom-right alpha.

  const std::vector<std::uint8_t> png = adapters::render_gl::encode_png(img);
  const std::vector<Chunk> chunks = parse_chunks(png);

  REQUIRE(chunks.size() >= 3);
  REQUIRE(chunks.front().type == "IHDR");
  REQUIRE(chunks.back().type == "IEND");
  REQUIRE(chunks.back().data.empty());

  const std::vector<std::uint8_t>& ihdr = chunks.front().data;
  REQUIRE(ihdr.size() == 13);
  CHECK(read_be32(ihdr, 0) == 3);
  CHECK(read_be32(ihdr, 4) == 2);
  CHECK(ihdr[8] == 8);  // Bit depth.
  CHECK(ihdr[9] == 6);  // Truecolor with alpha.
  CHECK(ihdr[10] == 0); // Compression.
  CHECK(ihdr[11] == 0); // Filter.
  CHECK(ihdr[12] == 0); // No interlace.

  const std::vector<std::uint8_t> expected = unfiltered_rows(img);
  CHECK(inflate(image_data(png), expected.size()) == expected);
}

TEST_CASE("encode_png compresses large images without losing a pixel", "[render][image][png]") {
  // A flat half and a noisy half, larger than deflate's 32 KiB window.
  ImageBuffer img = solid(200, 100, 1, 2, 3);
  std::uint32_t noise = 1;
  for (std::size_t i = img.rgba.size() / 2; i < img.rgba.size(); ++i) {
    noise = noise * 1664525U + 1013904223U;
    img.rgba[i] = static_cast<std::uint8_t>(noise >> 24U);
  }
  const std::vector<std::uint8_t> png = adapters::render_gl::encode_png(img);
  const std::vector<std::uint8_t> expected = unfiltered_rows(img);
  CHECK(inflate(image_data(png), expected.size()) == expected);
  CHECK(png.size() < expected.size() * 2 / 3);
}

TEST_CASE("encode_png takes sides of up to 65535 pixels", "[render][image][png]") {
  const std::vector<std::uint8_t> png = adapters::render_gl::encode_png(solid(65535, 1, 1, 2, 3));
  CHECK(read_be32(parse_chunks(png).front().data, 0) == 65535);
  CHECK_THROWS_AS(adapters::render_gl::encode_png(solid(65536, 1, 1, 2, 3)), std::invalid_argument);
  CHECK_THROWS_AS(adapters::render_gl::encode_png(solid(1, 65536, 1, 2, 3)), std::invalid_argument);
}

TEST_CASE("encode_png rejects a buffer whose size does not match its dimensions",
          "[render][image][png]") {
  ImageBuffer img = solid(2, 2, 0, 0, 0);
  img.rgba.pop_back();
  CHECK_THROWS_AS(adapters::render_gl::encode_png(img), std::invalid_argument);
  CHECK_THROWS_AS(adapters::render_gl::encode_png(ImageBuffer{}), std::invalid_argument);
}

TEST_CASE("write_png_file writes the encoded bytes", "[render][image][png]") {
  const ImageBuffer img = solid(5, 4, 9, 8, 7);
  const std::filesystem::path path =
      std::filesystem::temp_directory_path() / "spectrae_test_image_png.png";
  REQUIRE(adapters::render_gl::write_png_file(path, img));

  std::ifstream file(path, std::ios::binary);
  const std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(file),
                                        std::istreambuf_iterator<char>()};
  file.close();
  std::filesystem::remove(path);
  CHECK(bytes == adapters::render_gl::encode_png(img));

  CHECK_FALSE(adapters::render_gl::write_png_file(path / "missing_dir" / "x.png", img));
}

} // namespace
} // namespace spectrae
