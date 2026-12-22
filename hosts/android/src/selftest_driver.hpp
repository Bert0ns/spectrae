#pragma once

#include "adapters/audio_android/android_audio_source.hpp"
#include "adapters/render_gl/offscreen_framebuffer.hpp"
#include "app/director.hpp"
#include "hosts/android/selftest.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace spectrae::hosts::android {

// Connects a Selftest to the running Android host: samples the visualization on the GPU, reads the
// capture counters, writes the report, and says when to quit. Lives and dies with the GL context.
class SelftestDriver {
public:
  // nullptr without --selftest. With bad arguments the run writes a failure report and quits.
  static std::unique_ptr<SelftestDriver> from_args(int argc, char** argv);

  [[nodiscard]] Selftest& test() {
    return test_;
  }

  // Call every frame with the visualization, without the overlay, in framebuffer 0. Copies it to
  // the probe when a sample is due and maps that copy a few frames later. True if it did either.
  bool sample(std::uint32_t width, std::uint32_t height);

  struct FrameInfo {
    const app::Director& director;
    const adapters::audio_android::AndroidAudioSource* audio; // May be null.
    std::string_view engine = "native";
    std::uint64_t engine_switches = 0;
    double interval_seconds = 0.0;
    double render_ms = 0.0;
    std::uint64_t presets_loaded = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    double display_hz = 0.0;
    bool overlay_visible = false;
    FrameWork work;
  };
  // Records the presented frame. Returns true when the host should quit.
  bool end_frame(const FrameInfo& info);

  // Ends the run with a failure report: a startup or frame exception.
  void fail(std::string_view error);

  // Drops the GPU probe framebuffer when its GL context is lost.
  void release_gl();

private:
  SelftestDriver(SelftestArgs args);
  void write_report();

  Selftest test_;
  std::string error_;
  SelftestDevice device_;
  std::unique_ptr<adapters::render_gl::OffscreenFramebuffer> probe_;
  std::uint32_t probe_pixels_ = 0;           // GL pixel buffer of the last probe.
  std::optional<std::uint64_t> probe_frame_; // When the probe was filled, until it is read.
  adapters::audio_android::AndroidAudioStats baseline_;
  bool written_ = false;
  double held_seconds_ = 0.0;
};

} // namespace spectrae::hosts::android
