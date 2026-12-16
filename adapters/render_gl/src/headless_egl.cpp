#include "adapters/render_gl/headless_egl.hpp"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>

#include <algorithm>
#include <cstddef>
#include <format>
#include <stdexcept>
#include <string>
#include <string_view>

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

HeadlessEglContext::HeadlessEglContext(HeadlessGlApi api) : impl_(std::make_unique<Impl>()) {
  const bool gles = api == HeadlessGlApi::Gles30;
  Impl& egl = *impl_;
  egl.display = open_display();
  if (eglBindAPI(gles ? EGL_OPENGL_ES_API : EGL_OPENGL_API) != EGL_TRUE) {
    throw_egl("eglBindAPI");
  }

  const EGLint config_attribs[] = {EGL_SURFACE_TYPE,
                                   EGL_PBUFFER_BIT,
                                   EGL_RENDERABLE_TYPE,
                                   gles ? EGL_OPENGL_ES3_BIT : EGL_OPENGL_BIT,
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
    throw_egl(gles ? "eglChooseConfig (GLES 3.0, RGBA8)" : "eglChooseConfig (GL, RGBA8)");
  }

  const EGLint gles_attribs[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
  const EGLint core_attribs[] = {EGL_CONTEXT_MAJOR_VERSION,
                                 3,
                                 EGL_CONTEXT_MINOR_VERSION,
                                 3,
                                 EGL_CONTEXT_OPENGL_PROFILE_MASK,
                                 EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT,
                                 EGL_NONE};
  egl.context =
      eglCreateContext(egl.display, config, EGL_NO_CONTEXT, gles ? gles_attribs : core_attribs);
  if (egl.context == EGL_NO_CONTEXT) {
    throw_egl(gles ? "eglCreateContext (GLES 3.0)" : "eglCreateContext (GL 3.3 Core)");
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

} // namespace spectrae::adapters::render_gl
