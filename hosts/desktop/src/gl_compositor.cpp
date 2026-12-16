#include "hosts/desktop/gl_compositor.hpp"

#include <GLES3/gl3.h>

#include <array>
#include <format>
#include <stdexcept>
#include <string>

namespace spectrae::hosts::desktop {
namespace {

// One fullscreen triangle; the overlay image's first row is the top of the screen.
constexpr const char* kVertexShader = R"(#version 300 es
out vec2 v_uv;
void main() {
  vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
  v_uv = vec2(p.x, 1.0 - p.y);
  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)";

constexpr const char* kFragmentShader = R"(#version 300 es
precision mediump float;
uniform sampler2D u_overlay;
in vec2 v_uv;
out vec4 o_color;
void main() {
  o_color = texture(u_overlay, v_uv);
}
)";

void check_gl(const char* what) {
  const GLenum err = glGetError();
  if (err != GL_NO_ERROR) {
    throw std::runtime_error(std::format("GL error 0x{:04x} in {}", err, what));
  }
}

GLuint compile(GLenum type, const char* source) {
  const GLuint shader = glCreateShader(type);
  glShaderSource(shader, 1, &source, nullptr);
  glCompileShader(shader);
  GLint ok = GL_FALSE;
  glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
  if (ok != GL_TRUE) {
    std::array<char, 1024> log{};
    glGetShaderInfoLog(shader, static_cast<GLsizei>(log.size()), nullptr, log.data());
    glDeleteShader(shader);
    throw std::runtime_error(std::string("overlay shader: ") + log.data());
  }
  return shader;
}

struct ScopedShader {
  GLuint id = 0;
  explicit ScopedShader(GLuint shader) : id(shader) {}
  ~ScopedShader() {
    if (id != 0) {
      glDeleteShader(id);
    }
  }
  ScopedShader(const ScopedShader&) = delete;
  ScopedShader& operator=(const ScopedShader&) = delete;
};

} // namespace

struct GlCompositor::Impl {
  GLuint program = 0;
  GLuint vertex_array = 0;
  GLuint texture = 0;
  std::uint32_t texture_w = 0;
  std::uint32_t texture_h = 0;

  ~Impl() {
    if (texture != 0) {
      glDeleteTextures(1, &texture);
    }
    if (vertex_array != 0) {
      glDeleteVertexArrays(1, &vertex_array);
    }
    if (program != 0) {
      glDeleteProgram(program);
    }
  }
};

GlCompositor::GlCompositor() : impl_(std::make_unique<Impl>()) {
  {
    const ScopedShader vs(compile(GL_VERTEX_SHADER, kVertexShader));
    const ScopedShader fs(compile(GL_FRAGMENT_SHADER, kFragmentShader));
    impl_->program = glCreateProgram();
    glAttachShader(impl_->program, vs.id);
    glAttachShader(impl_->program, fs.id);
    glLinkProgram(impl_->program);
  }
  GLint linked = GL_FALSE;
  glGetProgramiv(impl_->program, GL_LINK_STATUS, &linked);
  if (linked != GL_TRUE) {
    throw std::runtime_error("overlay program failed to link");
  }
  glUseProgram(impl_->program);
  glUniform1i(glGetUniformLocation(impl_->program, "u_overlay"), 0);
  glUseProgram(0);

  glGenVertexArrays(1, &impl_->vertex_array);
  glGenTextures(1, &impl_->texture);
  glBindTexture(GL_TEXTURE_2D, impl_->texture);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glBindTexture(GL_TEXTURE_2D, 0);
  check_gl("GlCompositor setup");
}

GlCompositor::~GlCompositor() = default;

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

void GlCompositor::draw_overlay(const ui::RgbaImage& overlay, bool changed, std::uint32_t dst_fbo,
                                std::uint32_t dst_w, std::uint32_t dst_h) {
  if (overlay.width == 0 || overlay.height == 0) {
    return;
  }
  glActiveTexture(GL_TEXTURE0);
  glBindSampler(0, 0);
  glBindTexture(GL_TEXTURE_2D, impl_->texture);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
  glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
  glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
  const auto w = static_cast<GLsizei>(overlay.width);
  const auto h = static_cast<GLsizei>(overlay.height);
  if (overlay.width != impl_->texture_w || overlay.height != impl_->texture_h) {
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                 overlay.rgba.data());
    impl_->texture_w = overlay.width;
    impl_->texture_h = overlay.height;
  } else if (changed) {
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, overlay.rgba.data());
  }

  glBindFramebuffer(GL_FRAMEBUFFER, dst_fbo);
  glViewport(0, 0, static_cast<GLsizei>(dst_w), static_cast<GLsizei>(dst_h));
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_STENCIL_TEST);
  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_CULL_FACE);
  // The overlay is premultiplied, so its color is added as is. Destination alpha is kept as is,
  // so an alpha swapchain (Android) never turns translucent under the overlay.
  glEnable(GL_BLEND);
  glBlendEquation(GL_FUNC_ADD);
  glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
  glUseProgram(impl_->program);
  glBindVertexArray(impl_->vertex_array);
  glDrawArrays(GL_TRIANGLES, 0, 3);
  glBindVertexArray(0);
  glUseProgram(0);
  glDisable(GL_BLEND);
  glBindTexture(GL_TEXTURE_2D, 0);
  check_gl("GlCompositor::draw_overlay");
}

void GlCompositor::finish() {
  glFinish();
}

} // namespace spectrae::hosts::desktop
