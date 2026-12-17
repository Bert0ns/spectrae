#pragma once

#include <cstdint>
#include <string_view>
#include <vector>

namespace spectrae::ui {

// Tightly packed RGBA8, top row first.
struct RgbaImage {
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::vector<std::uint8_t> rgba;
};

// Where the pixels of DrawImageCmd come from, so ui/ never opens files.
class IImageProvider {
public:
  virtual ~IImageProvider() = default;

  // The image for `key` with straight (not premultiplied) alpha, or nullptr while there is none.
  // Called on the render thread for every draw, so it must not block. The pointer stays valid until
  // the next call.
  [[nodiscard]] virtual const RgbaImage* find_image(std::string_view key) = 0;
};

} // namespace spectrae::ui
