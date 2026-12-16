#pragma once

#include <SDL3/SDL.h>

#include <stdexcept>
#include <string>

namespace spectrae::hosts::desktop {

// No usable GL context on this machine (for example Windows without a GPU driver), as opposed to a
// failure while rendering.
class GlUnavailable : public std::runtime_error {
public:
  using std::runtime_error::runtime_error;
};

// An SDL window with a current GL context: OpenGL 3.3 Core on Windows (entry points loaded),
// GLES 3.0 through EGL on Linux. Needs an SdlSession. Throws GlUnavailable.
class GlWindow {
public:
  GlWindow(int width, int height, SDL_WindowFlags flags);
  ~GlWindow();
  GlWindow(const GlWindow&) = delete;
  GlWindow& operator=(const GlWindow&) = delete;

  [[nodiscard]] SDL_Window* window() const {
    return window_;
  }
  // GL_RENDERER, e.g. "NVIDIA GeForce RTX 4070/PCIe/SSE2".
  [[nodiscard]] std::string renderer() const;

private:
  void destroy();

  SDL_Window* window_ = nullptr;
  SDL_GLContext context_ = nullptr;
};

} // namespace spectrae::hosts::desktop
