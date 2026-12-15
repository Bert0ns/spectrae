#include "adapters/render_gl/headless_egl.hpp"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <format>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace spectrae::adapters::render_gl {
namespace {

bool has_extension(const char* extensions, std::string_view name) {
  if (extensions == nullptr) {
    return false;
  }
  std::string_view list(extensions);
  while (!list.empty()) {
    const std::size_t end = std::min(list.find(' '), list.size());
    if (list.substr(0, end) == name) {
      return true;
    }
    list.remove_prefix(std::min(end + 1, list.size()));
  }
  return false;
}

[[noreturn]] void throw_egl(const char* what) {
  throw std::runtime_error(std::format("EGL: {} failed (error {:#x})", what, eglGetError()));
}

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

// Mesa's surfaceless platform needs no X11, Wayland, or GPU device node.
EGLDisplay open_display() {
  if (has_extension(eglQueryString(EGL_NO_DISPLAY, EGL_EXTENSIONS),
                    "EGL_MESA_platform_surfaceless")) {
    const auto get_platform_display = reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(
        eglGetProcAddress("eglGetPlatformDisplayEXT"));
    if (get_platform_display != nullptr) {
      EGLDisplay display =
          get_platform_display(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
      if (display != EGL_NO_DISPLAY && eglInitialize(display, nullptr, nullptr) == EGL_TRUE) {
        return display;
      }
    }
  }
  EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
  if (display == EGL_NO_DISPLAY || eglInitialize(display, nullptr, nullptr) != EGL_TRUE) {
    throw_egl("eglInitialize");
  }
  return display;
}

} // namespace

struct HeadlessEglContext::Impl {
  EGLDisplay display = EGL_NO_DISPLAY;
  EGLSurface surface = EGL_NO_SURFACE;
  EGLContext context = EGL_NO_CONTEXT;
  std::string renderer;

  ~Impl() {
    if (display == EGL_NO_DISPLAY) {
      return;
    }
    eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    if (context != EGL_NO_CONTEXT) {
      eglDestroyContext(display, context);
    }
    if (surface != EGL_NO_SURFACE) {
      eglDestroySurface(display, surface);
    }
    eglTerminate(display);
  }
};

HeadlessEglContext::HeadlessEglContext() : impl_(std::make_unique<Impl>()) {
  Impl& egl = *impl_;
  egl.display = open_display();
  if (eglBindAPI(EGL_OPENGL_ES_API) != EGL_TRUE) {
    throw_egl("eglBindAPI");
  }

  const EGLint config_attribs[] = {EGL_SURFACE_TYPE,
                                   EGL_PBUFFER_BIT,
                                   EGL_RENDERABLE_TYPE,
                                   EGL_OPENGL_ES3_BIT,
                                   EGL_RED_SIZE,
                                   8,
                                   EGL_GREEN_SIZE,
                                   8,
                                   EGL_BLUE_SIZE,
                                   8,
                                   EGL_ALPHA_SIZE,
                                   8,
                                   EGL_NONE};
  EGLConfig config = nullptr;
  EGLint config_count = 0;
  if (eglChooseConfig(egl.display, config_attribs, &config, 1, &config_count) != EGL_TRUE ||
      config_count < 1) {
    throw_egl("eglChooseConfig (GLES 3.0, RGBA8)");
  }

  const EGLint context_attribs[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
  egl.context = eglCreateContext(egl.display, config, EGL_NO_CONTEXT, context_attribs);
  if (egl.context == EGL_NO_CONTEXT) {
    throw_egl("eglCreateContext (GLES 3.0)");
  }

  // Rendering goes to FBOs, so a surface is only needed when surfaceless contexts are not.
  if (!has_extension(eglQueryString(egl.display, EGL_EXTENSIONS), "EGL_KHR_surfaceless_context")) {
    const EGLint pbuffer_attribs[] = {EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE};
    egl.surface = eglCreatePbufferSurface(egl.display, config, pbuffer_attribs);
    if (egl.surface == EGL_NO_SURFACE) {
      throw_egl("eglCreatePbufferSurface");
    }
  }

  make_current();
  const auto* renderer = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
  egl.renderer = renderer != nullptr ? renderer : "";
}

HeadlessEglContext::~HeadlessEglContext() = default;

void HeadlessEglContext::make_current() {
  if (eglMakeCurrent(impl_->display, impl_->surface, impl_->surface, impl_->context) != EGL_TRUE) {
    throw_egl("eglMakeCurrent");
  }
}

std::string HeadlessEglContext::renderer() const {
  return impl_->renderer;
}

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
