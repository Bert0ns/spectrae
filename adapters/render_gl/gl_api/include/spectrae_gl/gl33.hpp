#pragma once

// The subset of desktop OpenGL 3.3 Core that Spectrae calls, with no system or SDL header: Windows
// ships only an OpenGL 1.1 gl.h, and opengl32.dll exports only 1.1, so newer entry points must be
// looked up at runtime once a context is current. Values and signatures follow the Khronos
// registry. To use another call or constant, add it here. Include "spectrae_gl/gl.hpp" instead of
// this file.

#include <cstddef>
#include <string>

using GLenum = unsigned int;
using GLbitfield = unsigned int;
using GLboolean = unsigned char;
using GLubyte = unsigned char;
using GLchar = char;
using GLint = int;
using GLuint = unsigned int;
using GLsizei = int;
using GLfloat = float;
using GLintptr = std::ptrdiff_t;
using GLsizeiptr = std::ptrdiff_t;

#define GL_FALSE 0
#define GL_NO_ERROR 0
#define GL_ZERO 0
#define GL_ONE 1
#define GL_TRUE 1
#define GL_MAP_READ_BIT 0x0001
#define GL_TRIANGLES 0x0004
#define GL_TRIANGLE_STRIP 0x0005
#define GL_DEPTH_BUFFER_BIT 0x00000100
#define GL_ONE_MINUS_SRC_ALPHA 0x0303
#define GL_STENCIL_BUFFER_BIT 0x00000400
#define GL_CULL_FACE 0x0B44
#define GL_DEPTH_TEST 0x0B71
#define GL_STENCIL_TEST 0x0B90
#define GL_BLEND 0x0BE2
#define GL_SCISSOR_TEST 0x0C11
#define GL_UNPACK_ROW_LENGTH 0x0CF2
#define GL_UNPACK_SKIP_ROWS 0x0CF3
#define GL_UNPACK_SKIP_PIXELS 0x0CF4
#define GL_UNPACK_ALIGNMENT 0x0CF5
#define GL_MAX_TEXTURE_SIZE 0x0D33
#define GL_PACK_ALIGNMENT 0x0D05
#define GL_TEXTURE_2D 0x0DE1
#define GL_UNSIGNED_BYTE 0x1401
#define GL_FLOAT 0x1406
#define GL_RED 0x1903
#define GL_RGBA 0x1908
#define GL_RENDERER 0x1F01
#define GL_VERSION 0x1F02
#define GL_EXTENSIONS 0x1F03
#define GL_NEAREST 0x2600
#define GL_LINEAR 0x2601
#define GL_LINEAR_MIPMAP_LINEAR 0x2703
#define GL_TEXTURE_MAG_FILTER 0x2800
#define GL_TEXTURE_MIN_FILTER 0x2801
#define GL_TEXTURE_WRAP_S 0x2802
#define GL_TEXTURE_WRAP_T 0x2803
#define GL_COLOR_BUFFER_BIT 0x00004000
#define GL_FUNC_ADD 0x8006
#define GL_RGBA8 0x8058
#define GL_CLAMP_TO_EDGE 0x812F
#define GL_DEPTH_STENCIL_ATTACHMENT 0x821A
#define GL_NUM_EXTENSIONS 0x821D
#define GL_R8 0x8229
#define GL_TEXTURE0 0x84C0
#define GL_TEXTURE1 0x84C1
#define GL_QUERY_RESULT 0x8866
#define GL_QUERY_RESULT_AVAILABLE 0x8867
#define GL_ARRAY_BUFFER 0x8892
#define GL_STREAM_READ 0x88E1
#define GL_DYNAMIC_DRAW 0x88E8
#define GL_PIXEL_PACK_BUFFER 0x88EB
#define GL_DEPTH24_STENCIL8 0x88F0
#define GL_FRAGMENT_SHADER 0x8B30
#define GL_VERTEX_SHADER 0x8B31
#define GL_COMPILE_STATUS 0x8B81
#define GL_LINK_STATUS 0x8B82
#define GL_DRAW_FRAMEBUFFER_BINDING 0x8CA6
#define GL_READ_FRAMEBUFFER 0x8CA8
#define GL_DRAW_FRAMEBUFFER 0x8CA9
#define GL_READ_FRAMEBUFFER_BINDING 0x8CAA
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#define GL_COLOR_ATTACHMENT0 0x8CE0
#define GL_FRAMEBUFFER 0x8D40
#define GL_RENDERBUFFER 0x8D41

// clang-format off
#define SPECTRAE_GL33_FUNCTIONS(X) \
  X(void, glActiveTexture, (GLenum)) \
  X(void, glAttachShader, (GLuint, GLuint)) \
  X(void, glBeginQuery, (GLenum, GLuint)) \
  X(void, glBindBuffer, (GLenum, GLuint)) \
  X(void, glBindFramebuffer, (GLenum, GLuint)) \
  X(void, glBindRenderbuffer, (GLenum, GLuint)) \
  X(void, glBindSampler, (GLuint, GLuint)) \
  X(void, glBindTexture, (GLenum, GLuint)) \
  X(void, glBindVertexArray, (GLuint)) \
  X(void, glBlendEquation, (GLenum)) \
  X(void, glBlendFuncSeparate, (GLenum, GLenum, GLenum, GLenum)) \
  X(void, glBlitFramebuffer, (GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum)) \
  X(void, glBufferData, (GLenum, GLsizeiptr, const void*, GLenum)) \
  X(GLenum, glCheckFramebufferStatus, (GLenum)) \
  X(void, glClear, (GLbitfield)) \
  X(void, glClearColor, (GLfloat, GLfloat, GLfloat, GLfloat)) \
  X(void, glColorMask, (GLboolean, GLboolean, GLboolean, GLboolean)) \
  X(void, glCompileShader, (GLuint)) \
  X(GLuint, glCreateProgram, ()) \
  X(GLuint, glCreateShader, (GLenum)) \
  X(void, glDeleteBuffers, (GLsizei, const GLuint*)) \
  X(void, glDeleteFramebuffers, (GLsizei, const GLuint*)) \
  X(void, glDeleteProgram, (GLuint)) \
  X(void, glDeleteQueries, (GLsizei, const GLuint*)) \
  X(void, glDeleteRenderbuffers, (GLsizei, const GLuint*)) \
  X(void, glDeleteShader, (GLuint)) \
  X(void, glDeleteTextures, (GLsizei, const GLuint*)) \
  X(void, glDeleteVertexArrays, (GLsizei, const GLuint*)) \
  X(void, glDisable, (GLenum)) \
  X(void, glDrawArrays, (GLenum, GLint, GLsizei)) \
  X(void, glDrawArraysInstanced, (GLenum, GLint, GLsizei, GLsizei)) \
  X(void, glEnable, (GLenum)) \
  X(void, glEnableVertexAttribArray, (GLuint)) \
  X(void, glEndQuery, (GLenum)) \
  X(void, glFinish, ()) \
  X(void, glFlush, ()) \
  X(void, glFramebufferRenderbuffer, (GLenum, GLenum, GLenum, GLuint)) \
  X(void, glFramebufferTexture2D, (GLenum, GLenum, GLenum, GLuint, GLint)) \
  X(void, glGenBuffers, (GLsizei, GLuint*)) \
  X(void, glGenFramebuffers, (GLsizei, GLuint*)) \
  X(void, glGenQueries, (GLsizei, GLuint*)) \
  X(void, glGenRenderbuffers, (GLsizei, GLuint*)) \
  X(void, glGenTextures, (GLsizei, GLuint*)) \
  X(void, glGenVertexArrays, (GLsizei, GLuint*)) \
  X(void, glGenerateMipmap, (GLenum)) \
  X(GLenum, glGetError, ()) \
  X(void, glGetIntegerv, (GLenum, GLint*)) \
  X(void, glGetProgramiv, (GLuint, GLenum, GLint*)) \
  X(void, glGetQueryObjectuiv, (GLuint, GLenum, GLuint*)) \
  X(void, glGetQueryiv, (GLenum, GLenum, GLint*)) \
  X(void, glGetShaderInfoLog, (GLuint, GLsizei, GLsizei*, GLchar*)) \
  X(void, glGetShaderiv, (GLuint, GLenum, GLint*)) \
  X(const GLubyte*, glGetString, (GLenum)) \
  X(const GLubyte*, glGetStringi, (GLenum, GLuint)) \
  X(GLint, glGetUniformLocation, (GLuint, const GLchar*)) \
  X(GLboolean, glIsEnabled, (GLenum)) \
  X(void, glLinkProgram, (GLuint)) \
  X(void*, glMapBufferRange, (GLenum, GLintptr, GLsizeiptr, GLbitfield)) \
  X(void, glPixelStorei, (GLenum, GLint)) \
  X(void, glReadPixels, (GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*)) \
  X(void, glRenderbufferStorage, (GLenum, GLenum, GLsizei, GLsizei)) \
  X(void, glShaderSource, (GLuint, GLsizei, const GLchar* const*, const GLint*)) \
  X(void, glTexImage2D, (GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*)) \
  X(void, glTexParameteri, (GLenum, GLenum, GLint)) \
  X(void, glTexSubImage2D, (GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void*)) \
  X(void, glUniform1f, (GLint, GLfloat)) \
  X(void, glUniform1fv, (GLint, GLsizei, const GLfloat*)) \
  X(void, glUniform1i, (GLint, GLint)) \
  X(void, glUniform2f, (GLint, GLfloat, GLfloat)) \
  X(void, glUniform2fv, (GLint, GLsizei, const GLfloat*)) \
  X(GLboolean, glUnmapBuffer, (GLenum)) \
  X(void, glUseProgram, (GLuint)) \
  X(void, glVertexAttribDivisor, (GLuint, GLuint)) \
  X(void, glVertexAttribPointer, (GLuint, GLint, GLenum, GLboolean, GLsizei, const void*)) \
  X(void, glViewport, (GLint, GLint, GLsizei, GLsizei))
// clang-format on

// Null until load_gl33() runs.
#define SPECTRAE_GL33_DECLARE(ret, name, args) inline ret(__stdcall* name) args = nullptr;
SPECTRAE_GL33_FUNCTIONS(SPECTRAE_GL33_DECLARE)
#undef SPECTRAE_GL33_DECLARE

namespace spectrae::gl {

// Looks up every function above; call it with the WGL context current, before any other GL call.
// Returns an empty string on success, otherwise the space-separated names that are missing (every
// call newer than OpenGL 1.1 when no context is current or Windows has no GPU driver).
[[nodiscard]] std::string load_gl33();

} // namespace spectrae::gl
