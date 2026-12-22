#include "ui/icons.hpp"

#include "embedded_icons.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <memory>
#include <new>
#include <span>
#include <stdexcept>
#include <string>

#define NANOSVG_IMPLEMENTATION
#include <nanosvg.h>
#define NANOSVGRAST_IMPLEMENTATION
#include <nanosvgrast.h>

namespace spectrae::ui {
namespace {

constexpr float kMaxIconPx = 2048.0F;

struct SvgDeleter {
  void operator()(NSVGimage* svg) const noexcept {
    nsvgDelete(svg);
  }
};
using Svg = std::unique_ptr<NSVGimage, SvgDeleter>;

struct RasterizerDeleter {
  void operator()(NSVGrasterizer* rasterizer) const noexcept {
    nsvgDeleteRasterizer(rasterizer);
  }
};

Svg parse(std::span<const unsigned char> data) {
  std::string text(data.begin(), data.end()); // The parser writes into its input.
  Svg svg(nsvgParse(text.data(), "px", 96.0F));
  if (svg == nullptr || svg->shapes == nullptr || !(svg->width > 0.0F) || !(svg->height > 0.0F)) {
    throw std::logic_error("embedded icon is not readable");
  }
  return svg;
}

NSVGimage* svg_for(IconId icon) {
  // In the order of IconId.
  static const std::array icons{
      parse(embedded::kIconChevronDown),  parse(embedded::kIconChevronLeft),
      parse(embedded::kIconChevronRight), parse(embedded::kIconChevronUp),
      parse(embedded::kIconClose),        parse(embedded::kIconExport),
      parse(embedded::kIconFullscreen),   parse(embedded::kIconGrid),
      parse(embedded::kIconHeart),        parse(embedded::kIconHeartFilled),
      parse(embedded::kIconHide),         parse(embedded::kIconImport),
      parse(embedded::kIconMood),         parse(embedded::kIconMore),
      parse(embedded::kIconMute),         parse(embedded::kIconPause),
      parse(embedded::kIconPin),          parse(embedded::kIconPinFilled),
      parse(embedded::kIconPlay),         parse(embedded::kIconPlayPause),
      parse(embedded::kIconSettings),     parse(embedded::kIconSkipNext),
      parse(embedded::kIconSkipPrevious), parse(embedded::kIconLogo),
  };
  static_assert(icons.size() == static_cast<std::size_t>(IconId::Logo) + 1U);
  return icons[static_cast<std::size_t>(icon)].get();
}

} // namespace

RgbaImage icon_bitmap(IconId icon, float size_px) {
  RgbaImage bitmap;
  if (!(size_px > 0.0F && size_px <= kMaxIconPx)) { // False for NaN.
    return bitmap;
  }
  const std::unique_ptr<NSVGrasterizer, RasterizerDeleter> rasterizer(nsvgCreateRasterizer());
  if (rasterizer == nullptr) {
    throw std::bad_alloc();
  }
  NSVGimage* svg = svg_for(icon);
  const auto side = static_cast<std::uint32_t>(std::ceil(size_px));
  bitmap.width = side;
  bitmap.height = side;
  bitmap.rgba.resize(std::size_t{side} * side * 4U);
  nsvgRasterize(rasterizer.get(), svg, 0.0F, 0.0F, size_px / std::max(svg->width, svg->height),
                bitmap.rgba.data(), static_cast<int>(side), static_cast<int>(side),
                static_cast<int>(side * 4U));
  return bitmap;
}

} // namespace spectrae::ui
