#include "selftest_driver.hpp"

#include <GLES3/gl3.h>
#include <SDL3/SDL_log.h>

#include <cstdio>
#include <exception>
#include <fstream>
#include <span>
#include <utility>

namespace spectrae::hosts::android {
namespace {

// Small enough that reading it back costs next to nothing.
constexpr std::uint32_t kProbeWidth = 64;
constexpr std::uint32_t kProbeHeight = 36;
constexpr GLsizeiptr kProbeBytes = GLsizeiptr{kProbeWidth} * kProbeHeight * 4;
// glReadPixels to memory waits for all queued GPU work, about 10 ms on the reference phone, so the
// probe goes through a pixel buffer that is mapped this many frames later.
constexpr std::uint64_t kProbeReadDelay = 4;
static_assert(kProbeReadDelay < Selftest::kSampleEvery);

using adapters::audio_android::AndroidCaptureMode;

const char* mode_name(AndroidCaptureMode mode) {
  switch (mode) {
  case AndroidCaptureMode::PlaybackCapture:
    return "playback";
  case AndroidCaptureMode::VisualizerSession0:
    return "visualizer";
  case AndroidCaptureMode::Microphone:
    return "mic";
  case AndroidCaptureMode::None:
    break;
  }
  return "none";
}

std::string gl_text(GLenum name) {
  const auto* text = reinterpret_cast<const char*>(glGetString(name));
  return text != nullptr ? text : "";
}

} // namespace

std::unique_ptr<SelftestDriver> SelftestDriver::from_args(int argc, char** argv) {
  SelftestArgs args = parse_selftest_args(
      std::span<const char* const>(argv, static_cast<std::size_t>(argc > 0 ? argc : 0)));
  if (!args.enabled) {
    return nullptr;
  }
  return std::unique_ptr<SelftestDriver>(new SelftestDriver(std::move(args)));
}

SelftestDriver::SelftestDriver(SelftestArgs args)
    : test_(std::move(args.options)), error_(std::move(args.error)) {
  SDL_Log("spectrae-selftest: start run_id=%s", test_.options().run_id.c_str());
}

bool SelftestDriver::sample(std::uint32_t width, std::uint32_t height) {
  if (written_) {
    return false;
  }
  if (probe_frame_ && test_.frames() >= *probe_frame_ + kProbeReadDelay) {
    probe_frame_.reset();
    glBindBuffer(GL_PIXEL_PACK_BUFFER, probe_pixels_);
    if (const void* pixels =
            glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, kProbeBytes, GL_MAP_READ_BIT)) {
      test_.add_pixel_sample({static_cast<const std::uint8_t*>(pixels), std::size_t{kProbeBytes}});
      glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
    }
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    return true;
  }
  if (!test_.wants_pixel_sample()) {
    return false;
  }
  if (!probe_) {
    probe_ = std::make_unique<adapters::render_gl::OffscreenFramebuffer>(kProbeWidth, kProbeHeight);
    glGenBuffers(1, &probe_pixels_);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, probe_pixels_);
    glBufferData(GL_PIXEL_PACK_BUFFER, kProbeBytes, nullptr, GL_STREAM_READ);
  }
  glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, probe_->target().framebuffer);
  glDisable(GL_SCISSOR_TEST);
  glBlitFramebuffer(0, 0, static_cast<GLint>(width), static_cast<GLint>(height), 0, 0, kProbeWidth,
                    kProbeHeight, GL_COLOR_BUFFER_BIT, GL_LINEAR);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, probe_->target().framebuffer);
  glBindBuffer(GL_PIXEL_PACK_BUFFER, probe_pixels_);
  glPixelStorei(GL_PACK_ALIGNMENT, 4);
  glReadPixels(0, 0, kProbeWidth, kProbeHeight, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
  glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  probe_frame_ = test_.frames();
  return true;
}

bool SelftestDriver::end_frame(const FrameInfo& info) {
  if (!error_.empty()) {
    write_report();
    return true;
  }
  if (written_) {
    held_seconds_ += info.interval_seconds;
    return held_seconds_ >= test_.options().hold_seconds;
  }
  const auto stats =
      info.audio != nullptr ? info.audio->stats() : adapters::audio_android::AndroidAudioStats{};
  if (test_.measurement_starts()) {
    baseline_ = stats;
  }
  const core::SpectrumSnapshot& spectrum = info.director.latest_spectrum();
  test_.add_spectrum(spectrum.rms, spectrum.beat_detected);
  test_.add_frame(info.interval_seconds, info.render_ms, info.overlay_visible, info.work);
  if (!test_.finished()) {
    return false;
  }

  device_.engine = info.engine.empty() ? "native" : std::string(info.engine);
  device_.engine_switches = info.engine_switches;
  device_.gl_renderer = gl_text(GL_RENDERER);
  device_.gl_version = gl_text(GL_VERSION);
  if (info.audio != nullptr) {
    device_.capture_mode = mode_name(info.audio->capture_mode());
    device_.capture_reason = info.audio->mode_reason();
  }
  device_.width = info.width;
  device_.height = info.height;
  device_.display_hz = info.display_hz;
  device_.final_scale = info.director.latest_resolution().scale;
  device_.presets_loaded = info.presets_loaded;
  device_.capture_callbacks = stats.push_calls - baseline_.push_calls;
  device_.overrun_dropped_frames = stats.overrun_dropped_frames - baseline_.overrun_dropped_frames;
  device_.stale_dropped_frames = stats.stale_dropped_frames - baseline_.stale_dropped_frames;
  write_report();
  return false;
}

void SelftestDriver::fail(std::string_view error) {
  if (error_.empty()) {
    error_ = error;
  }
  write_report();
}

void SelftestDriver::release_gl() {
  probe_.reset();
  glDeleteBuffers(1, &probe_pixels_);
  probe_pixels_ = 0;
  probe_frame_.reset();
}

void SelftestDriver::write_report() {
  if (written_) {
    return;
  }
  written_ = true;
  const std::string& path = test_.options().out_path;
  if (path.empty()) {
    SDL_Log("spectrae-selftest: no report path: %s", error_.c_str());
    return;
  }
  try {
    // Written aside and renamed, so the host never reads a partial report.
    const std::string partial = path + ".tmp";
    std::ofstream file(partial);
    file << test_.json(device_, error_);
    file.close();
    if (!file || std::rename(partial.c_str(), path.c_str()) != 0) {
      SDL_Log("spectrae-selftest: cannot write %s", path.c_str());
      return;
    }
    SDL_Log("spectrae-selftest: done frames=%llu report=%s",
            static_cast<unsigned long long>(test_.frames()), path.c_str());
  } catch (const std::exception& e) {
    SDL_Log("spectrae-selftest: cannot write report: %s", e.what());
  }
}

} // namespace spectrae::hosts::android
