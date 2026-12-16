#include "adapters/render_gl/offscreen_framebuffer.hpp"

#include "spectrae_gl/gl.hpp"

#include <cstddef>
#include <cstring>
#include <format>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace spectrae::adapters::render_gl {
namespace {

void check_gl(const char* what) {
  const GLenum first = glGetError();
  if (first == GL_NO_ERROR) {
    return;
  }
  std::string errors = std::format("{:#x}", first);
  for (int i = 0; i < 64; ++i) {
    const GLenum next = glGetError();
    if (next == GL_NO_ERROR) {
      break;
    }
    errors += std::format(", {:#x}", next);
  }
  throw std::runtime_error(std::format("GL: {} failed (error {})", what, errors));
}

struct ScissorDisableGuard {
  GLboolean was_enabled = GL_FALSE;

  ScissorDisableGuard() : was_enabled(glIsEnabled(GL_SCISSOR_TEST)) {
    if (was_enabled == GL_TRUE) {
      glDisable(GL_SCISSOR_TEST);
    }
  }

  ~ScissorDisableGuard() {
    if (was_enabled == GL_TRUE) {
      glEnable(GL_SCISSOR_TEST);
    }
  }

  ScissorDisableGuard(const ScissorDisableGuard&) = delete;
  ScissorDisableGuard& operator=(const ScissorDisableGuard&) = delete;
};

} // namespace

struct OffscreenFramebuffer::Impl {
  struct Resources {
    GLuint framebuffer = 0;
    GLuint color = 0;
    GLuint depth_stencil = 0;

    ~Resources() {
      if (framebuffer != 0) {
        glDeleteFramebuffers(1, &framebuffer);
      }
      if (depth_stencil != 0) {
        glDeleteRenderbuffers(1, &depth_stencil);
      }
      if (color != 0) {
        glDeleteTextures(1, &color);
      }
    }
  };

  Resources res;
  std::uint32_t width = 0;
  std::uint32_t height = 0;

  void allocate(std::uint32_t new_width, std::uint32_t new_height) {
    if (new_width == 0 || new_height == 0) {
      throw std::invalid_argument("OffscreenFramebuffer: size must be non-zero");
    }
    constexpr auto kMaxDim = static_cast<std::uint32_t>(std::numeric_limits<GLsizei>::max());
    if (new_width > kMaxDim || new_height > kMaxDim) {
      throw std::invalid_argument("OffscreenFramebuffer: size exceeds GLsizei range");
    }
    const auto w = static_cast<GLsizei>(new_width);
    const auto h = static_cast<GLsizei>(new_height);

    Resources next;
    glGenFramebuffers(1, &next.framebuffer);
    glGenTextures(1, &next.color);
    glGenRenderbuffers(1, &next.depth_stencil);

    glBindTexture(GL_TEXTURE_2D, next.color);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glBindTexture(GL_TEXTURE_2D, 0);

    glBindRenderbuffer(GL_RENDERBUFFER, next.depth_stencil);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, w, h);
    glBindRenderbuffer(GL_RENDERBUFFER, 0);

    glBindFramebuffer(GL_FRAMEBUFFER, next.framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, next.color, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER,
                              next.depth_stencil);
    check_gl("OffscreenFramebuffer allocation");
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
      throw std::runtime_error("GL: offscreen framebuffer is incomplete");
    }
    {
      // New storage is undefined; start from opaque black without scissor clipping.
      ScissorDisableGuard scissor_guard;
      glViewport(0, 0, w, h);
      glClearColor(0.0F, 0.0F, 0.0F, 1.0F);
      glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
      check_gl("OffscreenFramebuffer clear");
    }

    std::swap(res.framebuffer, next.framebuffer);
    std::swap(res.color, next.color);
    std::swap(res.depth_stencil, next.depth_stencil);
    width = new_width;
    height = new_height;
  }
};

OffscreenFramebuffer::OffscreenFramebuffer(std::uint32_t width, std::uint32_t height)
    : impl_(std::make_unique<Impl>()) {
  impl_->allocate(width, height);
}

OffscreenFramebuffer::~OffscreenFramebuffer() = default;

ports::RenderTarget OffscreenFramebuffer::target() const {
  return {impl_->res.framebuffer, impl_->width, impl_->height};
}

void OffscreenFramebuffer::resize(std::uint32_t width, std::uint32_t height) {
  impl_->allocate(width, height);
}

ImageBuffer OffscreenFramebuffer::read_pixels() const {
  const std::size_t row_bytes = std::size_t{impl_->width} * 4;
  ImageBuffer image{impl_->width, impl_->height,
                    std::vector<std::uint8_t>(row_bytes * impl_->height)};
  std::vector<std::uint8_t> bottom_up(image.rgba.size());

  glBindFramebuffer(GL_FRAMEBUFFER, impl_->res.framebuffer);
  glPixelStorei(GL_PACK_ALIGNMENT, 1);
  glReadPixels(0, 0, static_cast<GLsizei>(impl_->width), static_cast<GLsizei>(impl_->height),
               GL_RGBA, GL_UNSIGNED_BYTE, bottom_up.data());
  check_gl("glReadPixels");

  for (std::size_t y = 0; y < impl_->height; ++y) {
    std::memcpy(&image.rgba[y * row_bytes], &bottom_up[(impl_->height - 1 - y) * row_bytes],
                row_bytes);
  }
  return image;
}

} // namespace spectrae::adapters::render_gl
