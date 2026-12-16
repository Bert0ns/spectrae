#pragma once

// The one GL header for code that runs on both OpenGL ES 3.0 (Linux EGL, Android) and desktop
// OpenGL 3.3 Core (Windows). It only stands in for the platform's GL header; it exposes nothing of
// adapters/render_gl. Use only calls and constants that exist in both APIs.
#if defined(_WIN32)
#include "spectrae_gl/gl33.hpp"
#else
#include <GLES3/gl3.h>
#endif

#include "spectrae_gl/gl_support.hpp"

#include <string_view>

namespace spectrae::gl {

// GL_VERSION of the current context, empty without one.
[[nodiscard]] inline std::string_view current_version() {
  const auto* version = reinterpret_cast<const char*>(glGetString(GL_VERSION));
  return version != nullptr ? std::string_view(version) : std::string_view();
}

} // namespace spectrae::gl
