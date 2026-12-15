#pragma once

#include "adapters/render_gl/image_buffer.hpp"
#include "ports/i_visualizer_engine.hpp"

#include <cstdint>
#include <memory>
#include <string>

namespace spectrae::adapters::render_gl {

// An OpenGL ES 3.0 context with no window or display server, made current on the constructing
// thread. Prefers Mesa's surfaceless platform (llvmpipe in CI) and falls back to the default
// display. Throws std::runtime_error if no context can be created.
class HeadlessEglContext {
public:
  HeadlessEglContext();
  ~HeadlessEglContext();
  HeadlessEglContext(const HeadlessEglContext&) = delete;
  HeadlessEglContext& operator=(const HeadlessEglContext&) = delete;

  void make_current();

  // GL_RENDERER, e.g. "llvmpipe (LLVM 17.0.6, 256 bits)".
  [[nodiscard]] std::string renderer() const;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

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
