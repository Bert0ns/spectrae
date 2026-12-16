#pragma once

#include "adapters/render_gl/image_buffer.hpp"
#include "ports/i_visualizer_engine.hpp"

#include <cstdint>
#include <memory>

namespace spectrae::adapters::render_gl {

// An RGBA8 color texture plus a depth/stencil renderbuffer attached to one framebuffer object.
// Needs a current context for its whole lifetime. Throws std::runtime_error if the framebuffer is
// incomplete or a GL call fails.
class OffscreenFramebuffer {
public:
  OffscreenFramebuffer(std::uint32_t width, std::uint32_t height);
  ~OffscreenFramebuffer();
  OffscreenFramebuffer(const OffscreenFramebuffer&) = delete;
  OffscreenFramebuffer& operator=(const OffscreenFramebuffer&) = delete;

  [[nodiscard]] ports::RenderTarget target() const;
  void resize(std::uint32_t width, std::uint32_t height);

  // Reads the color attachment back, flipped so the top row comes first.
  [[nodiscard]] ImageBuffer read_pixels() const;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace spectrae::adapters::render_gl
