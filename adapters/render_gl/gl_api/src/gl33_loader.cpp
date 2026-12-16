#include "spectrae_gl/gl33.hpp"
#include "spectrae_gl/gl_support.hpp"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

namespace spectrae::gl {
namespace {

// Already loaded by whoever created the context; kept for the life of the process.
HMODULE opengl32() {
  static const HMODULE module = LoadLibraryW(L"opengl32.dll");
  return module;
}

void* from_library(const char* name) {
  return opengl32() != nullptr ? reinterpret_cast<void*>(GetProcAddress(opengl32(), name))
                               : nullptr;
}

void* from_context(const char* name) {
  using WglGetProcAddress = PROC(WINAPI*)(LPCSTR);
  static const auto lookup = reinterpret_cast<WglGetProcAddress>(from_library("wglGetProcAddress"));
  return lookup != nullptr ? reinterpret_cast<void*>(lookup(name)) : nullptr;
}

} // namespace

std::string load_gl33() {
  std::string missing;
#define SPECTRAE_GL33_LOAD(ret, name, args)                                                        \
  name = reinterpret_cast<decltype(name)>(resolve_gl_proc(#name, from_context, from_library));     \
  if (name == nullptr) {                                                                           \
    missing += missing.empty() ? #name : " " #name;                                                \
  }
  SPECTRAE_GL33_FUNCTIONS(SPECTRAE_GL33_LOAD)
#undef SPECTRAE_GL33_LOAD
  return missing;
}

} // namespace spectrae::gl
