#include "frame_blender.hpp"

#include "spectrae_gl/gl.hpp"

#include <cstddef>
#include <stdexcept>
#include <string>

namespace spectrae::adapters::engine_projectm {
namespace {

// Draws one triangle that covers the whole viewport; needs no vertex buffer.
constexpr const char* kVertexShader = R"(
void main() {
  vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)";

constexpr const char* kFragmentShader = R"(
#ifdef GL_ES
precision highp float;
precision highp sampler2D;
#endif

uniform sampler2D u_previous;
uniform sampler2D u_newest;
uniform float u_blend;

out vec4 o_color;

void main() {
  ivec2 at = ivec2(gl_FragCoord.xy);
  o_color = mix(texelFetch(u_previous, at, 0), texelFetch(u_newest, at, 0), u_blend);
}
)";

GLuint compile(GLenum type, const char* source) {
  const GLuint shader = glCreateShader(type);
  const std::array<const char*, 2> parts{gl::glsl_version_line(gl::current_version()), source};
  glShaderSource(shader, static_cast<GLsizei>(parts.size()), parts.data(), nullptr);
  glCompileShader(shader);
  GLint ok = GL_FALSE;
  glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
  if (ok != GL_TRUE) {
    std::array<char, 1024> log{};
    glGetShaderInfoLog(shader, static_cast<GLsizei>(log.size()), nullptr, log.data());
    glDeleteShader(shader);
    throw std::runtime_error(std::string("FrameBlender: shader compile failed: ") + log.data());
  }
  return shader;
}

} // namespace

FrameBlender::~FrameBlender() {
  delete_pictures();
  if (program_ != 0) {
    glDeleteProgram(program_);
    glDeleteVertexArrays(1, &vertex_array_);
  }
}

void FrameBlender::create_program() {
  const GLuint vs = compile(GL_VERTEX_SHADER, kVertexShader);
  GLuint fs = 0;
  try {
    fs = compile(GL_FRAGMENT_SHADER, kFragmentShader);
  } catch (...) {
    glDeleteShader(vs);
    throw;
  }
  const GLuint linked = glCreateProgram();
  glAttachShader(linked, vs);
  glAttachShader(linked, fs);
  glLinkProgram(linked);
  glDeleteShader(vs);
  glDeleteShader(fs);
  GLint ok = GL_FALSE;
  glGetProgramiv(linked, GL_LINK_STATUS, &ok);
  if (ok != GL_TRUE) {
    glDeleteProgram(linked);
    throw std::runtime_error("FrameBlender: program link failed");
  }
  program_ = linked;
  glGenVertexArrays(1, &vertex_array_);
  u_blend_ = glGetUniformLocation(program_, "u_blend");
  glUseProgram(program_);
  glUniform1i(glGetUniformLocation(program_, "u_previous"), 0);
  glUniform1i(glGetUniformLocation(program_, "u_newest"), 1);
  glUseProgram(0);
}

void FrameBlender::delete_pictures() {
  for (Picture& picture : pictures_) {
    if (picture.framebuffer != 0) {
      glDeleteFramebuffers(1, &picture.framebuffer);
      glDeleteTextures(1, &picture.texture);
    }
    picture = {};
  }
  count_ = 0;
}

bool FrameBlender::resize(std::uint32_t width, std::uint32_t height) {
  if (width == width_ && height == height_ && pictures_[0].framebuffer != 0) {
    return false;
  }
  if (program_ == 0) {
    create_program();
  }
  delete_pictures();
  width_ = width;
  height_ = height;
  glActiveTexture(GL_TEXTURE0);
  for (Picture& picture : pictures_) {
    glGenTextures(1, &picture.texture);
    glBindTexture(GL_TEXTURE_2D, picture.texture);
    // No mipmaps: the default minification filter would make the texture incomplete.
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, static_cast<GLsizei>(width),
                 static_cast<GLsizei>(height), 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glGenFramebuffers(1, &picture.framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, picture.framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, picture.texture, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
      throw std::runtime_error("FrameBlender: framebuffer incomplete");
    }
  }
  glBindTexture(GL_TEXTURE_2D, 0);
  return true;
}

std::uint32_t FrameBlender::next_picture() {
  newest_ = 1 - newest_;
  count_ = count_ < 2 ? count_ + 1 : 2;
  return pictures_[newest_].framebuffer;
}

void FrameBlender::draw(double blend, std::uint32_t target_framebuffer) {
  const std::size_t previous = count_ < 2 ? newest_ : 1 - newest_;
  glBindFramebuffer(GL_FRAMEBUFFER, target_framebuffer);
  glViewport(0, 0, static_cast<GLsizei>(width_), static_cast<GLsizei>(height_));
  glDisable(GL_BLEND);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_STENCIL_TEST);
  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_CULL_FACE);
  glUseProgram(program_);
  glUniform1f(u_blend_, static_cast<float>(blend));
  // A sampler object left by libprojectM would replace the filters of these textures.
  glBindSampler(0, 0);
  glBindSampler(1, 0);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, pictures_[newest_].texture);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, pictures_[previous].texture);
  glBindVertexArray(vertex_array_);
  glDrawArrays(GL_TRIANGLES, 0, 3);
  glBindVertexArray(0);
  glUseProgram(0);
  glBindTexture(GL_TEXTURE_2D, 0);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, 0);
  glActiveTexture(GL_TEXTURE0);
}

} // namespace spectrae::adapters::engine_projectm
