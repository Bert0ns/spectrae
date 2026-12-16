#pragma once

#include "ui/software_raster.hpp"

#include <cstdint>
#include <memory>

namespace spectrae::hosts::desktop {

// Presents a frame: upscales the engine's internal render to the output framebuffer, then
// alpha-blends the overlay texture on top. Needs a current GLES 3.0 context for its lifetime.
// Throws std::runtime_error if a shader fails to build or a GL call fails.
class GlCompositor {
public:
  GlCompositor();
  ~GlCompositor();
  GlCompositor(const GlCompositor&) = delete;
  GlCompositor& operator=(const GlCompositor&) = delete;

  // Scales the bottom-left `src_w` x `src_h` of `src_fbo` to fill `dst_fbo` (`dst_w` x `dst_h`).
  void blit(std::uint32_t src_fbo, std::uint32_t src_w, std::uint32_t src_h, std::uint32_t dst_fbo,
            std::uint32_t dst_w, std::uint32_t dst_h);

  // Blends a top-row-first premultiplied-alpha RGBA overlay over `dst_fbo`. Re-uploads it only
  // when `changed` (or its size differs from the last upload).
  void draw_overlay(const ui::RgbaImage& overlay, bool changed, std::uint32_t dst_fbo,
                    std::uint32_t dst_w, std::uint32_t dst_h);

  // Waits for the GPU (glFinish), so the caller's timer covers the GPU work of the frame.
  static void finish();

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace spectrae::hosts::desktop
