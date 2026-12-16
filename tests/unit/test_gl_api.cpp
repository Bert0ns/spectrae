#include "spectrae_gl/gl.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <string>
#include <string_view>

namespace spectrae::gl {
namespace {

TEST_CASE("the shader version line follows the context's GL_VERSION", "[gl]") {
  const auto line = [](std::string_view version) {
    return std::string_view(glsl_version_line(version));
  };
  CHECK(line("OpenGL ES 3.2 V@0830.0 (GIT@abc)") == "#version 300 es\n");
  CHECK(line("OpenGL ES 3.0 Mesa 25.2.8") == "#version 300 es\n");
  CHECK(line("3.3.0 NVIDIA 591.59") == "#version 330 core\n");
  CHECK(line("4.5 (Core Profile) Mesa 25.2.8") == "#version 330 core\n");
}

int g_context_proc = 0;
int g_library_proc = 0;

void* library_lookup(const char* /*name*/) {
  return &g_library_proc;
}

TEST_CASE("GL entry points come from the context, then from the GL library", "[gl]") {
  CHECK(resolve_gl_proc(
            "glCreateShader", [](const char*) -> void* { return &g_context_proc; },
            library_lookup) == &g_context_proc);

  // Every value a WGL driver may return for a function it does not know.
  static std::intptr_t miss = 0;
  for (const std::intptr_t value : {0, 1, 2, 3, -1}) {
    miss = value;
    INFO("wglGetProcAddress returned " << value);
    CHECK(resolve_gl_proc(
              "glClear", [](const char*) { return reinterpret_cast<void*>(miss); },
              library_lookup) == &g_library_proc);
  }
  CHECK(resolve_gl_proc(
            "glNope", [](const char*) -> void* { return nullptr; },
            [](const char*) -> void* { return nullptr; }) == nullptr);
}

#if defined(_WIN32)
TEST_CASE("load_gl33 without a context names the missing calls instead of crashing", "[gl]") {
  const std::string missing = load_gl33();
  CHECK(missing.find("glCreateShader") != std::string::npos);
  // OpenGL 1.1 comes from opengl32.dll itself.
  CHECK(missing.find("glClear ") == std::string::npos);
  CHECK(glClear != nullptr);
}
#endif

} // namespace
} // namespace spectrae::gl
