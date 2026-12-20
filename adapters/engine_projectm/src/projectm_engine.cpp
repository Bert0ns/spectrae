#include "adapters/engine_projectm/projectm_engine.hpp"

#include "core/user_settings.hpp"
#include "spectrae_gl/gl.hpp"

#include <projectM-4/projectM.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <stdexcept>
#include <system_error>
#include <utility>
#include <vector>

// std::srand() below must seed the rand() that libprojectM calls, so on Windows both sides need the
// same C runtime: the DLL one (/MD).
#if defined(_MSC_VER) && !defined(_DLL)
#error "ProjectMEngine needs the DLL C runtime (/MD or /MDd)"
#endif

namespace spectrae::adapters::engine_projectm {
namespace {

constexpr double kMinFps = 1.0;
constexpr double kMaxFps = 1000.0;

float finite_or_zero(float value) {
  return std::isfinite(value) ? value : 0.0F;
}

void drain_gl_errors() {
  while (glGetError() != GL_NO_ERROR) {
  }
}

void check_gl(const char* what) {
  const GLenum error = glGetError();
  if (error != GL_NO_ERROR) {
    throw std::runtime_error(std::format("GL: {} failed (error {:#x})", what, error));
  }
}

} // namespace

struct ProjectMEngine::Impl {
  ProjectMConfig config;
  projectm_handle handle = nullptr;
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  float bass_scale = 1.0F;
  bool load_failed = false;
  // The newest sanitized block, mono or stereo. Kept until libprojectM exists, see
  // ensure_created().
  std::vector<float> pcm;
  std::size_t pcm_channels = 2;

  explicit Impl(ProjectMConfig cfg) : config(std::move(cfg)) {}

  ~Impl() {
    if (handle != nullptr) {
      projectm_destroy(handle);
    }
  }

  Impl(const Impl&) = delete;
  Impl& operator=(const Impl&) = delete;

  static void on_load_failed(const char* filename, const char* message, void* user_data) {
    auto* self = static_cast<Impl*>(user_data);
    self->load_failed = true;
    if (self->config.on_preset_error) {
      self->config.on_preset_error(filename != nullptr ? filename : "",
                                   message != nullptr ? message : "preset load failed");
    }
  }

  // Needs a current GLES 3.0 or OpenGL 3.3 Core context.
  void ensure_created() {
    if (handle != nullptr) {
      return;
    }
    std::srand(config.rng_seed);
    handle = projectm_create();
    if (handle == nullptr) {
      throw std::runtime_error("ProjectMEngine: projectm_create failed (no current GL context?)");
    }
    projectm_set_preset_locked(handle, true);
    projectm_set_hard_cut_enabled(handle, false);
    projectm_set_bass_scale(handle, bass_scale);
    projectm_set_mesh_size(handle, config.mesh_width, config.mesh_height);
    projectm_set_preset_switch_failed_event_callback(handle, &Impl::on_load_failed, this);
    if (!config.texture_search_paths.empty()) {
      std::vector<const char*> paths;
      paths.reserve(config.texture_search_paths.size());
      for (const std::string& path : config.texture_search_paths) {
        paths.push_back(path.c_str());
      }
      projectm_set_texture_search_paths(handle, paths.data(), paths.size());
    }
    // The director submits a tick's audio before it loads the first preset. Without that block the
    // first frame would render silence, which is all black for waveform presets.
    add_pcm();
  }

  void add_pcm() {
    if (!pcm.empty()) {
      projectm_pcm_add_float(handle, pcm.data(),
                             static_cast<unsigned int>(pcm.size() / pcm_channels),
                             pcm_channels == 1 ? PROJECTM_MONO : PROJECTM_STEREO);
    }
  }
};

ProjectMEngine::ProjectMEngine(ProjectMConfig config)
    : impl_(std::make_unique<Impl>(std::move(config))) {}

ProjectMEngine::~ProjectMEngine() = default;

ports::EngineCapabilities ProjectMEngine::capabilities() const {
  return {"projectm", true, true, true};
}

void ProjectMEngine::submit_audio(const core::AudioFrame& frame) {
  Impl& s = *impl_;
  if (frame.channels == 0 || frame.interleaved_pcm.size() < frame.channels) {
    return;
  }
  const std::size_t in_channels = frame.channels;
  const std::size_t out_channels = in_channels == 1 ? 1 : 2;
  const std::size_t samples = frame.interleaved_pcm.size() / in_channels;
  s.pcm.resize(samples * out_channels);
  for (std::size_t i = 0; i < samples; ++i) {
    for (std::size_t c = 0; c < out_channels; ++c) {
      s.pcm[i * out_channels + c] = finite_or_zero(frame.interleaved_pcm[i * in_channels + c]);
    }
  }
  s.pcm_channels = out_channels;
  if (s.handle != nullptr) {
    s.add_pcm();
  }
}

bool ProjectMEngine::load_preset(const ports::PresetRef& preset,
                                 const ports::Transition& transition) {
  std::error_code ec;
  Impl& s = *impl_;
  if (preset.path.empty() || !std::filesystem::is_regular_file(preset.path, ec)) {
    if (s.config.on_preset_error) {
      s.config.on_preset_error(preset.path, "preset file not found");
    }
    return false;
  }
  s.ensure_created();
  const bool smooth =
      std::isfinite(transition.duration_seconds) && transition.duration_seconds > 0.0;
  if (smooth) {
    projectm_set_soft_cut_duration(s.handle, transition.duration_seconds);
  }
  s.load_failed = false;
  std::srand(s.config.rng_seed);
  projectm_load_preset_file(s.handle, preset.path.c_str(), smooth);
  return !s.load_failed;
}

void ProjectMEngine::render_frame(const core::FrameTime& time, const ports::RenderTarget& target) {
  if (target.width == 0 || target.height == 0) {
    return;
  }
  Impl& s = *impl_;
  s.ensure_created();
  drain_gl_errors();
  if (target.width != s.width || target.height != s.height) {
    projectm_set_window_size(s.handle, target.width, target.height);
    s.width = target.width;
    s.height = target.height;
  }
  if (std::isfinite(time.delta_seconds) && time.delta_seconds > 0.0) {
    const double fps = std::clamp(1.0 / time.delta_seconds, kMinFps, kMaxFps);
    projectm_set_fps(s.handle, static_cast<std::int32_t>(std::lround(fps)));
  }
  // libprojectM reads its wall clock for negative frame times, so never pass one.
  projectm_set_frame_time(s.handle,
                          std::isfinite(time.seconds) ? std::max(0.0, time.seconds) : 0.0);
  projectm_opengl_render_frame_fbo(s.handle, target.framebuffer);
  check_gl("ProjectMEngine::render_frame");
}

void ProjectMEngine::set_mesh_size(std::uint32_t width, std::uint32_t height) {
  Impl& s = *impl_;
  s.config.mesh_width = width;
  s.config.mesh_height = height;
  if (s.handle != nullptr) {
    projectm_set_mesh_size(s.handle, width, height);
  }
}

void ProjectMEngine::set_bass_reaction_percent(int percent) {
  Impl& s = *impl_;
  s.bass_scale = static_cast<float>(std::clamp(percent, core::kMinBassReactionPercent,
                                               core::kMaxBassReactionPercent)) /
                 100.0F;
  if (s.handle != nullptr) {
    projectm_set_bass_scale(s.handle, s.bass_scale);
  }
}

} // namespace spectrae::adapters::engine_projectm
