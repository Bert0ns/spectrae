#include "adapters/engine_native/native_shader_engine.hpp"

#include "core/audio_features.hpp"

#include "spectrae_gl/gl.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <format>
#include <stdexcept>
#include <string>
#include <vector>

namespace spectrae::adapters::engine_native {
namespace {

constexpr std::size_t kBands = 64;
constexpr float kMinHz = 20.0F;
constexpr float kMaxHz = 16000.0F;
// Per-second decay rates, so bars and beat flashes fall off smoothly between audio blocks.
constexpr float kBandDecay = 6.0F;
constexpr float kBeatDecay = 8.0F;

enum class Mode : int { SpectrumBars = 0, RadialWave = 1 };

// Shader bodies have no #version line: compile() puts the one for the current context first.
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
precision highp int;
#endif

uniform vec2 u_resolution;
uniform float u_time;
uniform float u_bass;
uniform float u_mid;
uniform float u_treble;
uniform float u_rms;
uniform float u_beat;
uniform int u_preset_mode;
uniform float u_spectrum[64];

out vec4 o_color;

const float TAU = 6.28318531;

vec3 palette(float t) {
  return 0.5 + 0.5 * cos(TAU * (t + vec3(0.0, 0.33, 0.67)));
}

// Spectrum level for x in [0, 1], low frequencies first.
float band(float x) {
  return u_spectrum[clamp(int(x * 64.0), 0, 63)];
}

// A dim, slowly drifting gradient so silence is never pure black; loudness lifts it.
vec3 background(vec2 uv) {
  float glow = 0.05 + 0.02 * sin(u_time * 0.5 + uv.x * 3.0);
  glow += 0.3 * u_bass * (1.0 - uv.y) + 0.25 * u_rms;
  return vec3(0.02, 0.015, 0.05) + glow * palette(0.6 + 0.1 * uv.y);
}

vec3 spectrum_bars(vec2 uv) {
  float level = band(uv.x);
  float cell = fract(uv.x * 64.0);
  float bar = step(0.12, cell) * step(cell, 0.88) * step(uv.y, level);
  vec3 tint = palette(uv.x * 0.8 + u_time * 0.05 + u_treble * 0.2) * (0.6 + 0.4 * u_beat);
  return mix(background(uv), tint * (0.6 + 0.4 * uv.y), bar);
}

vec3 radial_wave(vec2 uv) {
  vec2 p = (gl_FragCoord.xy - 0.5 * u_resolution) / min(u_resolution.x, u_resolution.y);
  float r = length(p);
  float angle = atan(p.y, p.x + 1e-6) + u_time * 0.2;
  // Mirror the spectrum around the circle so there is no seam.
  float x = abs(fract(angle / TAU) * 2.0 - 1.0);
  float radius = 0.18 + 0.22 * band(x) + 0.05 * u_beat;
  float ring = exp(-abs(r - radius) * (90.0 - 50.0 * u_rms));
  vec3 tint = palette(x * 0.5 + u_time * 0.07 + u_treble * 0.3);
  return background(uv) + tint * ring * (0.5 + 0.5 * u_beat + 0.5 * u_mid);
}

void main() {
  vec2 uv = gl_FragCoord.xy / u_resolution;
  vec3 color = u_preset_mode == 1 ? radial_wave(uv) : spectrum_bars(uv);
  o_color = vec4(clamp(color, 0.0, 1.0), 1.0);
}
)";

void check_gl(const char* what) {
  const GLenum error = glGetError();
  if (error != GL_NO_ERROR) {
    throw std::runtime_error(std::format("GL: {} failed (error {:#x})", what, error));
  }
}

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
    throw std::runtime_error(std::string("NativeShaderEngine: shader compile failed: ") +
                             log.data());
  }
  return shader;
}

// Maps an FFT magnitude to [0, 1] over a -60 dB to 0 dB range.
float to_level(float magnitude) {
  if (!(magnitude > 1e-3F)) {
    return 0.0F;
  }
  return std::clamp((20.0F * std::log10(magnitude) + 60.0F) / 60.0F, 0.0F, 1.0F);
}

float finite_or_zero(float value) {
  return std::isfinite(value) ? value : 0.0F;
}

} // namespace

struct NativeShaderEngine::Impl {
  Mode mode = Mode::SpectrumBars;

  core::AudioAnalyzer analyzer;
  std::vector<float> pcm; // Scratch: submitted PCM with non-finite samples zeroed.
  std::array<float, kBands> spectrum{};
  float bass = 0.0F;
  float mid = 0.0F;
  float treble = 0.0F;
  float rms = 0.0F;
  float beat = 0.0F;

  GLuint program = 0;
  GLuint vertex_array = 0;
  GLint u_resolution = -1;
  GLint u_time = -1;
  GLint u_bass = -1;
  GLint u_mid = -1;
  GLint u_treble = -1;
  GLint u_rms = -1;
  GLint u_beat = -1;
  GLint u_preset_mode = -1;
  GLint u_spectrum = -1;

  ~Impl() {
    if (program != 0) {
      glDeleteProgram(program);
      glDeleteVertexArrays(1, &vertex_array);
    }
  }

  void init_gl() {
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
      throw std::runtime_error("NativeShaderEngine: program link failed");
    }

    program = linked;
    glGenVertexArrays(1, &vertex_array);
    u_resolution = glGetUniformLocation(program, "u_resolution");
    u_time = glGetUniformLocation(program, "u_time");
    u_bass = glGetUniformLocation(program, "u_bass");
    u_mid = glGetUniformLocation(program, "u_mid");
    u_treble = glGetUniformLocation(program, "u_treble");
    u_rms = glGetUniformLocation(program, "u_rms");
    u_beat = glGetUniformLocation(program, "u_beat");
    u_preset_mode = glGetUniformLocation(program, "u_preset_mode");
    u_spectrum = glGetUniformLocation(program, "u_spectrum");
    check_gl("NativeShaderEngine setup");
  }

  // Groups FFT bins into kBands log-spaced bands from kMinHz to kMaxHz, keeping each band's peak.
  void update_spectrum(const core::SpectrumSnapshot& snap, std::uint32_t sample_rate, float decay) {
    const std::size_t bins = snap.magnitudes.size();
    const float hz_per_bin = static_cast<float>(sample_rate) / static_cast<float>(2 * bins);
    for (std::size_t k = 0; k < kBands; ++k) {
      const float t0 = static_cast<float>(k) / kBands;
      const float t1 = static_cast<float>(k + 1) / kBands;
      // Bands narrower than one bin (the lowest ones) read the nearest bin; DC is skipped.
      const std::size_t lo = std::max<std::size_t>(
          1, static_cast<std::size_t>(kMinHz * std::pow(kMaxHz / kMinHz, t0) / hz_per_bin));
      const std::size_t hi = std::max(
          lo, static_cast<std::size_t>(kMinHz * std::pow(kMaxHz / kMinHz, t1) / hz_per_bin));
      float peak = 0.0F;
      for (std::size_t bin = lo; bin <= hi && bin < bins; ++bin) {
        peak = std::max(peak, snap.magnitudes[bin]);
      }
      spectrum[k] = std::max(to_level(peak), spectrum[k] * decay);
    }
  }
};

NativeShaderEngine::NativeShaderEngine() : impl_(std::make_unique<Impl>()) {}

NativeShaderEngine::~NativeShaderEngine() = default;

ports::EngineCapabilities NativeShaderEngine::capabilities() const {
  return {"native", false, false};
}

void NativeShaderEngine::submit_audio(const core::AudioFrame& frame) {
  if (frame.channels == 0 || frame.sample_rate == 0 ||
      frame.interleaved_pcm.size() < frame.channels) {
    return;
  }
  Impl& s = *impl_;
  s.pcm.assign(frame.interleaved_pcm.begin(), frame.interleaved_pcm.end());
  std::ranges::transform(s.pcm, s.pcm.begin(), finite_or_zero);
  const core::SpectrumSnapshot& snap =
      s.analyzer.process({s.pcm, frame.sample_rate, frame.channels});

  const float seconds =
      static_cast<float>(s.pcm.size() / frame.channels) / static_cast<float>(frame.sample_rate);
  const float band_decay = std::exp(-seconds * kBandDecay);
  s.update_spectrum(snap, frame.sample_rate, band_decay);
  s.bass = std::max(to_level(snap.bass), s.bass * band_decay);
  s.mid = std::max(to_level(snap.mid), s.mid * band_decay);
  s.treble = std::max(to_level(snap.treble), s.treble * band_decay);
  s.rms = std::max(std::min(snap.rms, 1.0F), s.rms * band_decay);
  s.beat = snap.beat_detected ? 1.0F : s.beat * std::exp(-seconds * kBeatDecay);
}

bool NativeShaderEngine::load_preset(const ports::PresetRef& preset,
                                     const ports::Transition& /*transition*/) {
  if (preset.id == kSpectrumBars) {
    impl_->mode = Mode::SpectrumBars;
  } else if (preset.id == kRadialWave) {
    impl_->mode = Mode::RadialWave;
  } else {
    return false;
  }
  return true;
}

void NativeShaderEngine::render_frame(const core::FrameTime& time,
                                      const ports::RenderTarget& target) {
  if (target.width == 0 || target.height == 0) {
    return;
  }
  Impl& s = *impl_;
  if (s.program == 0) {
    s.init_gl();
  }

  glBindFramebuffer(GL_FRAMEBUFFER, target.framebuffer);
  glViewport(0, 0, static_cast<GLsizei>(target.width), static_cast<GLsizei>(target.height));
  glDisable(GL_BLEND);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_STENCIL_TEST);
  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_CULL_FACE);

  glUseProgram(s.program);
  glUniform2f(s.u_resolution, static_cast<float>(target.width), static_cast<float>(target.height));
  glUniform1f(s.u_time, static_cast<float>(time.seconds));
  glUniform1f(s.u_bass, s.bass);
  glUniform1f(s.u_mid, s.mid);
  glUniform1f(s.u_treble, s.treble);
  glUniform1f(s.u_rms, s.rms);
  glUniform1f(s.u_beat, s.beat);
  glUniform1i(s.u_preset_mode, static_cast<GLint>(s.mode));
  glUniform1fv(s.u_spectrum, static_cast<GLsizei>(kBands), s.spectrum.data());

  glBindVertexArray(s.vertex_array);
  glDrawArrays(GL_TRIANGLES, 0, 3);
  glBindVertexArray(0);
  glUseProgram(0);
  check_gl("NativeShaderEngine::render_frame");
}

void NativeShaderEngine::set_mesh_size(std::uint32_t /*width*/, std::uint32_t /*height*/) {}

void NativeShaderEngine::set_bass_reaction_percent(int /*percent*/) {}

void NativeShaderEngine::set_catch_up(bool /*allowed*/) {}

} // namespace spectrae::adapters::engine_native
