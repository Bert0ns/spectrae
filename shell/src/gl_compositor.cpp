#include "shell/gl_compositor.hpp"

#include "shell/host_support.hpp"

#include "spectrae_gl/gl.hpp"

#include <array>
#include <format>
#include <stdexcept>
#include <string>
#include <string_view>

namespace spectrae::shell {
namespace {

void check_gl(const char* what) {
  const GLenum err = glGetError();
  if (err != GL_NO_ERROR) {
    throw std::runtime_error(std::format("GL error 0x{:04x} in {}", err, what));
  }
}

} // namespace

void GlCompositor::blit(std::uint32_t src_fbo, std::uint32_t src_w, std::uint32_t src_h,
                        std::uint32_t dst_fbo, std::uint32_t dst_w, std::uint32_t dst_h) {
  glBindFramebuffer(GL_READ_FRAMEBUFFER, src_fbo);
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, dst_fbo);
  glDisable(GL_SCISSOR_TEST);
  const GLenum filter = (src_w == dst_w && src_h == dst_h) ? GL_NEAREST : GL_LINEAR;
  glBlitFramebuffer(0, 0, static_cast<GLint>(src_w), static_cast<GLint>(src_h), 0, 0,
                    static_cast<GLint>(dst_w), static_cast<GLint>(dst_h), GL_COLOR_BUFFER_BIT,
                    filter);
  glBindFramebuffer(GL_FRAMEBUFFER, dst_fbo);
  check_gl("GlCompositor::blit");
}

void GlCompositor::finish() {
  glFinish();
}

namespace {

// Core in desktop OpenGL 3.3; on GLES from GL_EXT_disjoint_timer_query (same values), which
// GLES3/gl3.h does not define. Only the extension has the disjoint flag.
constexpr GLenum kTimeElapsed = 0x88BF;
constexpr GLenum kQueryCounterBits = 0x8864;
constexpr GLenum kGpuDisjointExt = 0x8FBB;

bool has_extension(std::string_view name) {
  GLint count = 0;
  glGetIntegerv(GL_NUM_EXTENSIONS, &count);
  for (GLint i = 0; i < count; ++i) {
    const auto* ext =
        reinterpret_cast<const char*>(glGetStringi(GL_EXTENSIONS, static_cast<GLuint>(i)));
    if (ext != nullptr && name == ext) {
      return true;
    }
  }
  return false;
}

void drain_gl_errors() {
  for (int i = 0; i < 16 && glGetError() != GL_NO_ERROR; ++i) {
  }
}

} // namespace

struct GpuFrameTimer::Impl {
  std::array<GLuint, GpuFrameTimer::kQueriesInFlight> queries{};
  GpuQueryRing ring{GpuFrameTimer::kQueriesInFlight};
  bool supported = false;
  bool has_disjoint = false;

  // True when a GPU clock change or similar event made the results in flight meaningless.
  [[nodiscard]] bool disjoint() const {
    GLint value = 0;
    if (has_disjoint) {
      glGetIntegerv(kGpuDisjointExt, &value);
    }
    return value != 0;
  }

  ~Impl() {
    if (!supported) {
      return;
    }
    if (ring.active()) {
      glEndQuery(kTimeElapsed);
    }
    glDeleteQueries(static_cast<GLsizei>(queries.size()), queries.data());
  }
};

GpuFrameTimer::GpuFrameTimer() : impl_(std::make_unique<Impl>()) {
  impl_->has_disjoint = gl::is_gles_version(gl::current_version());
  if (impl_->has_disjoint && !has_extension("GL_EXT_disjoint_timer_query")) {
    drain_gl_errors();
    return;
  }
  // Some drivers list the GLES extension but reject the ES 3.0 query entry points for it, or report
  // a zero-bit counter that never yields a time: probe once, so either turns the timer off instead
  // of surfacing as a GL error (or a stream of zeros) in the frame.
  drain_gl_errors();
  GLint bits = 0;
  glGetQueryiv(kTimeElapsed, kQueryCounterBits, &bits);
  if (glGetError() != GL_NO_ERROR || bits <= 0) {
    drain_gl_errors();
    return;
  }
  glGenQueries(static_cast<GLsizei>(impl_->queries.size()), impl_->queries.data());
  glBeginQuery(kTimeElapsed, impl_->queries[0]);
  glEndQuery(kTimeElapsed);
  (void)impl_->disjoint();
  if (glGetError() != GL_NO_ERROR) {
    glDeleteQueries(static_cast<GLsizei>(impl_->queries.size()), impl_->queries.data());
    drain_gl_errors();
    return;
  }
  impl_->supported = true;
  // The probe used slot 0: account for it, and never read its result.
  (void)impl_->ring.begin();
  impl_->ring.end();
  impl_->ring.discard_in_flight();
}

GpuFrameTimer::~GpuFrameTimer() = default;

bool GpuFrameTimer::supported() const {
  return impl_->supported;
}

void GpuFrameTimer::begin() {
  if (!impl_->supported) {
    return;
  }
  // With every query still in flight, skip this frame rather than wait for one.
  if (const auto slot = impl_->ring.begin()) {
    glBeginQuery(kTimeElapsed, impl_->queries[*slot]);
  }
}

void GpuFrameTimer::end() {
  if (!impl_->ring.active()) {
    return;
  }
  glEndQuery(kTimeElapsed);
  impl_->ring.end();
}

void GpuFrameTimer::discard_in_flight() {
  impl_->ring.discard_in_flight();
}

std::optional<double> GpuFrameTimer::poll() {
  Impl& t = *impl_;
  if (!t.supported) {
    return std::nullopt;
  }
  if (t.disjoint()) {
    t.ring.discard_in_flight();
  }
  std::optional<double> latest;
  while (const auto slot = t.ring.next_to_collect()) {
    const GLuint query = t.queries[*slot];
    GLuint available = GL_FALSE;
    glGetQueryObjectuiv(query, GL_QUERY_RESULT_AVAILABLE, &available);
    if (available == GL_FALSE) {
      break;
    }
    GLuint elapsed_ns = 0;
    glGetQueryObjectuiv(query, GL_QUERY_RESULT, &elapsed_ns);
    if (t.ring.collect()) {
      latest = static_cast<double>(elapsed_ns) * 1e-6;
    }
  }
  return latest;
}

std::optional<double> FrameCostMeter::begin_frame() {
  const std::optional<double> gpu_ms = timer_.poll();
  tracker_.add_gpu_sample(gpu_ms);
  timer_.begin();
  return gpu_ms;
}

void FrameCostMeter::end_frame(double tick_ms, bool sleeps) {
  timer_.end();
  if (sleeps) {
    // The query's end must reach the GPU before the limiter sleeps, or the sleep counts as GPU
    // time. Presenting usually flushes, but not on every driver.
    glFlush();
  }
  cost_ms_ = tracker_.cost_ms(tick_ms);
}

void FrameCostMeter::discard() {
  timer_.discard_in_flight();
  tracker_.reset();
  cost_ms_ = 0.0;
}

} // namespace spectrae::shell
