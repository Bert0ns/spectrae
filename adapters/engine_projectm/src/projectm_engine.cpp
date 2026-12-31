#include "adapters/engine_projectm/projectm_engine.hpp"

#include "core/step_pacer.hpp"
#include "core/user_settings.hpp"
#include "frame_blender.hpp"
#include "preset_preparer.hpp"
#include "spectrae_gl/gl.hpp"

#include <projectM-4/projectM.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <format>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

// std::srand() below must seed the rand() that libprojectM calls, so on Windows both sides need the
// same C runtime: the DLL one (/MD).
#if defined(_MSC_VER) && !defined(_DLL)
#error "ProjectMEngine needs the DLL C runtime (/MD or /MDd)"
#endif

namespace spectrae::adapters::engine_projectm {
namespace {

constexpr std::size_t kPcmChannels = 2;
// libprojectM hears the last 576 frames per step, so this is plenty for the steps of one frame.
constexpr std::ptrdiff_t kMaxPendingSamples = 4096 * kPcmChannels;

float finite_or_zero(float value) {
  return std::isfinite(value) ? value : 0.0F;
}

void drain_gl_errors() {
  while (glGetError() != GL_NO_ERROR) {
  }
}

void check_gl(const char* what, GLenum error = glGetError()) {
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
  bool load_failed = false;
  float bass_scale = 1.0F;
  // Sanitized stereo that no step has seen yet, the oldest first. The director submits a frame's
  // audio before it loads the first preset: without that audio the first frame would render
  // silence, which is all black for waveform presets.
  std::vector<float> pcm;
  core::StepPacer pacer;
  FrameBlender blender;
  double step_time = 0.0; // Of the newest step, in seconds.
  // Created lazily after projectm_create() so the shared worker never starts before libprojectM's
  // static shaders are initialized. Destroyed without waiting for the worker thread.
  std::optional<PresetPreparer> preparer;

  explicit Impl(ProjectMConfig cfg) : config(std::move(cfg)) {}

  ~Impl() {
    preparer.reset(); // Cancels queued work and detaches immediately; never joins the worker.
    if (handle != nullptr) {
      projectm_destroy(handle);
    }
  }

  Impl(const Impl&) = delete;
  Impl& operator=(const Impl&) = delete;

  void report_error(std::string_view preset, std::string_view reason) noexcept {
    load_failed = true;
    if (config.on_preset_error) {
      try {
        config.on_preset_error(preset, reason);
      } catch (...) {
      }
    }
  }

  static void on_load_failed(const char* filename, const char* message, void* user_data) noexcept {
    auto* self = static_cast<Impl*>(user_data);
    self->report_error(filename != nullptr ? filename : "",
                       message != nullptr ? message : "preset load failed");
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
    projectm_set_mesh_size(handle, config.mesh_width, config.mesh_height);
    projectm_set_bass_scale(handle, bass_scale);
    projectm_set_preset_switch_failed_event_callback(handle, &Impl::on_load_failed, this);
    if (!config.texture_search_paths.empty()) {
      std::vector<const char*> paths;
      paths.reserve(config.texture_search_paths.size());
      for (const std::string& path : config.texture_search_paths) {
        paths.push_back(path.c_str());
      }
      projectm_set_texture_search_paths(handle, paths.data(), paths.size());
    }
  }

  // Gives libprojectM the pending audio of step `step` out of `steps`, so that two steps of a frame
  // hear one half each, as two frames would.
  void add_pcm(int step, int steps) {
    const std::size_t frames = pcm.size() / kPcmChannels;
    const auto part = [&](int index) {
      return frames * static_cast<std::size_t>(index) / static_cast<std::size_t>(steps);
    };
    if (const std::size_t count = part(step + 1) - part(step); count > 0) {
      projectm_pcm_add_float(handle, pcm.data() + part(step) * kPcmChannels,
                             static_cast<unsigned int>(count), PROJECTM_STEREO);
    }
  }
};

ProjectMEngine::ProjectMEngine(ProjectMConfig config)
    : impl_(std::make_unique<Impl>(std::move(config))) {}

ProjectMEngine::~ProjectMEngine() = default;

ports::EngineCapabilities ProjectMEngine::capabilities() const {
  return {"projectm", true, true};
}

void ProjectMEngine::submit_audio(const core::AudioFrame& frame) {
  Impl& s = *impl_;
  if (frame.channels == 0 || frame.interleaved_pcm.size() < frame.channels) {
    return;
  }
  const std::size_t channels = frame.channels;
  const std::size_t samples = frame.interleaved_pcm.size() / channels;
  for (std::size_t i = 0; i < samples; ++i) {
    s.pcm.push_back(finite_or_zero(frame.interleaved_pcm[i * channels]));
    s.pcm.push_back(finite_or_zero(frame.interleaved_pcm[i * channels + (channels > 1 ? 1 : 0)]));
  }
  if (std::ssize(s.pcm) > kMaxPendingSamples) {
    s.pcm.erase(s.pcm.begin(), s.pcm.end() - kMaxPendingSamples);
  }
}

void ProjectMEngine::prepare_preset(const ports::PresetRef& preset) {
  Impl& s = *impl_;
  // The first load creates libprojectM and initializes its static shaders; nothing can be prepared
  // before that.
  if (s.handle == nullptr) {
    return;
  }
  if (!s.preparer) {
    if (preset.path.empty()) {
      return;
    }
    s.preparer.emplace(PrepareHooks{s.config.on_prepare_start, s.config.on_prepare_done});
  }
  s.preparer->prepare(preset.path);
}

bool ProjectMEngine::load_preset(const ports::PresetRef& preset,
                                 const ports::Transition& transition) {
  Impl& s = *impl_;
  if (!read_file_stamp(preset.path).valid) {
    s.report_error(preset.path, "preset file not found");
    return false;
  }
  s.ensure_created();
  const bool smooth =
      std::isfinite(transition.duration_seconds) && transition.duration_seconds > 0.0;
  if (smooth) {
    projectm_set_soft_cut_duration(s.handle, transition.duration_seconds);
  }
  PreparedPreset prepared = s.preparer ? s.preparer->take(preset.path) : nullptr;
  if (prepared == nullptr) {
    prepared.reset(projectm_prepare_preset_file(preset.path.c_str()));
  }
  if (prepared == nullptr) {
    s.report_error(preset.path, "out of memory");
    return false;
  }
  s.load_failed = false;
  // Preparing draws no randomness, so what plays does not depend on where it happened.
  std::srand(s.config.rng_seed);
  projectm_load_prepared_preset(s.handle, prepared.get(), smooth);
  if (!s.load_failed && !smooth) {
    // A cut shows nothing of the old preset, not even mixed into the first frame.
    s.pacer.restart();
    s.blender.forget();
  }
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
    s.pacer.restart(); // libprojectM starts over in its new buffers.
  }

  const core::StepPlan plan = s.pacer.advance(time.delta_seconds);
  if (plan.interpolated) {
    s.blender.resize(target.width, target.height);
  } else {
    s.blender.forget(); // Steps go straight to the target, so no picture stays current.
  }
  if (plan.steps > 0) {
    projectm_set_fps(s.handle, static_cast<std::int32_t>(std::lround(1.0 / plan.step_seconds)));
    // The newest step lies up to one step ahead of the frame, which shows a mix with the one
    // before. libprojectM reads its wall clock for negative frame times, so never pass one.
    double newest = std::isfinite(time.seconds)
                        ? std::max(0.0, time.seconds + (1.0 - plan.blend) * plan.step_seconds)
                        : 0.0;
    if (newest < s.step_time && s.step_time - newest < plan.step_seconds) {
      newest = s.step_time; // Uneven frames may not turn the time back.
    }
    const double previous = std::min(s.step_time, newest);
    s.step_time = newest;
    for (int step = 0; step < plan.steps; ++step) {
      s.add_pcm(step, plan.steps);
      const int left = plan.steps - 1 - step;
      projectm_set_frame_time(s.handle, newest - (newest - previous) * left / plan.steps);
      if (left > 0) {
        projectm_opengl_advance_frame(s.handle);
      } else {
        projectm_opengl_render_frame_fbo(s.handle, plan.interpolated ? s.blender.next_picture()
                                                                     : target.framebuffer);
      }
    }
    s.pcm.clear();
  }
  if (plan.interpolated) {
    s.blender.draw(plan.blend, target.framebuffer);
  }
  check_gl("ProjectMEngine::render_frame");
  if (s.preparer) {
    check_gl("ProjectMEngine::submit_shaders", s.preparer->submit_shaders(s.handle));
  }
}

void ProjectMEngine::set_catch_up(bool allowed) {
  impl_->pacer.set_catch_up(allowed);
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
  percent = std::clamp(percent, core::kMinBassReactionPercent, core::kMaxBassReactionPercent);
  s.bass_scale = static_cast<float>(percent) / 100.0F;
  if (s.handle != nullptr) {
    projectm_set_bass_scale(s.handle, s.bass_scale);
  }
}

} // namespace spectrae::adapters::engine_projectm
