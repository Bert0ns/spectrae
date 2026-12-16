#pragma once

#include <cstdint>
#include <string_view>

// GL helpers that make no GL call, so they are testable without a context.
namespace spectrae::gl {

// `version` is GL_VERSION: OpenGL ES contexts report "OpenGL ES <major>.<minor> ...", desktop ones
// start with the number.
[[nodiscard]] constexpr bool is_gles_version(std::string_view version) {
  return version.starts_with("OpenGL ES");
}

// First line of every shader. The bodies stay within what GLSL ES 3.00 and GLSL 3.30 share, with
// precision statements under #ifdef GL_ES, so one source builds on both APIs.
[[nodiscard]] constexpr const char* glsl_version_line(std::string_view version) {
  return is_gles_version(version) ? "#version 300 es\n" : "#version 330 core\n";
}

using ProcLookup = void* (*)(const char* name);

// Asks the context first (wglGetProcAddress), then the GL library itself. WGL only knows entry
// points newer than OpenGL 1.1, and some drivers report a miss as 1, 2, 3, or -1 instead of null.
[[nodiscard]] inline void* resolve_gl_proc(const char* name, ProcLookup from_context,
                                           ProcLookup from_library) {
  void* proc = from_context(name);
  const auto value = reinterpret_cast<std::intptr_t>(proc);
  return (value >= -1 && value <= 3) ? from_library(name) : proc;
}

} // namespace spectrae::gl
