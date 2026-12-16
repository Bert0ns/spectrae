#pragma once

#include <cstdint>
#include <memory>
#include <string>

namespace spectrae::adapters::render_gl {

enum class HeadlessGlApi : std::uint8_t {
  Gles30,   // What Linux and Android run.
  GlCore33, // What Windows runs, so Linux tests can cover that path on llvmpipe.
};

// A GL context with no window or display server, made current on the constructing thread. Prefers
// Mesa's surfaceless platform (llvmpipe in CI) and falls back to the default display. Throws
// std::runtime_error if no context can be created.
class HeadlessEglContext {
public:
  explicit HeadlessEglContext(HeadlessGlApi api = HeadlessGlApi::Gles30);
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

} // namespace spectrae::adapters::render_gl
