#include "gl_window.hpp"

#include "spectrae_gl/gl.hpp"

namespace spectrae::hosts::desktop {
namespace {

#if defined(_WIN32)
constexpr int kProfile = SDL_GL_CONTEXT_PROFILE_CORE;
constexpr int kMinorVersion = 3;
constexpr const char* kApiName = "OpenGL 3.3 Core";
#else
constexpr int kProfile = SDL_GL_CONTEXT_PROFILE_ES;
constexpr int kMinorVersion = 0;
constexpr const char* kApiName = "OpenGL ES 3.0";
#endif

[[noreturn]] void throw_unavailable(const std::string& reason) {
  throw GlUnavailable(std::string(kApiName) + " is unavailable: " + reason);
}

} // namespace

GlWindow::GlWindow(int width, int height, SDL_WindowFlags flags) {
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, kProfile);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, kMinorVersion);
  SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
  window_ = SDL_CreateWindow("Spectrae", width, height, flags | SDL_WINDOW_OPENGL);
  if (window_ == nullptr) {
    throw_unavailable(std::string("SDL_CreateWindow: ") + SDL_GetError());
  }
  // SDL makes the new context current.
  context_ = SDL_GL_CreateContext(window_);
  if (context_ == nullptr) {
    const std::string error = SDL_GetError();
    destroy();
    throw_unavailable("SDL_GL_CreateContext: " + error);
  }
#if defined(_WIN32)
  if (const std::string missing = gl::load_gl33(); !missing.empty()) {
    destroy();
    throw_unavailable("the driver lacks " + missing);
  }
#endif
}

GlWindow::~GlWindow() {
  destroy();
}

void GlWindow::destroy() {
  if (context_ != nullptr) {
    SDL_GL_DestroyContext(context_);
    context_ = nullptr;
  }
  if (window_ != nullptr) {
    SDL_DestroyWindow(window_);
    window_ = nullptr;
  }
}

std::string GlWindow::renderer() const {
  const auto* renderer = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
  return renderer != nullptr ? renderer : "";
}

} // namespace spectrae::hosts::desktop
