#pragma once

#include "ui/layout.hpp"

#include <cstdint>
#include <string_view>
#include <vector>

namespace spectrae::ui {

struct RgbaImage {
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::vector<std::uint8_t> rgba;
};

[[nodiscard]] RgbaImage make_solid_image(std::uint32_t width, std::uint32_t height,
                                         ColorRgba color);

[[nodiscard]] RgbaImage make_test_pattern(std::uint32_t width, std::uint32_t height);

void draw_rect_cmd(RgbaImage& target, const DrawRectCmd& cmd);

void draw_text_cmd(RgbaImage& target, const DrawTextCmd& cmd);

void rasterize_draw_list(RgbaImage& target, const DrawList& draw_list);

[[nodiscard]] RgbaImage render_gallery_frame(const LayoutResult& layout);

[[nodiscard]] RgbaImage downsample_image(const RgbaImage& src, std::uint32_t dst_width,
                                         std::uint32_t dst_height);

void blit_image(RgbaImage& dst, const RgbaImage& src, std::uint32_t dst_x, std::uint32_t dst_y);

} // namespace spectrae::ui
