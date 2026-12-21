#pragma once

#include "hosts/desktop/desktop_controller.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The pure half of the on-device selftest that `./x hw phone` drives: argument parsing, the
// scripted overlay input, the telemetry counters, and the JSON report. No SDL, JNI, or GL, and time
// only arrives as arguments, so desktop unit tests cover it.
namespace spectrae::hosts::android {

inline constexpr int kSelftestSchema = 1;

struct SelftestOptions {
  // The run ends once both are reached.
  std::uint32_t frames = 600;
  double seconds = 10.0;
  // Keeps rendering this long after the report is written, so the host can take a screenshot.
  double hold_seconds = 6.0;
  std::string engine = "auto"; // auto | projectm | native
  std::string audio = "visualizer";
  std::string run_id;
  std::string out_path; // Required: where the report is written on the device.
};

struct SelftestArgs {
  bool enabled = false; // argv held --selftest.
  SelftestOptions options;
  std::string error; // Why an enabled selftest cannot run; empty when it can.
};

// Reads the argv SpectraeActivity builds from its intent extras (argv[0] is ignored).
[[nodiscard]] SelftestArgs parse_selftest_args(std::span<const char* const> argv);

// What the host knows at the end of the run and the counters below do not.
struct SelftestDevice {
  std::string engine;
  std::uint64_t engine_switches = 0;
  std::string gl_renderer;
  std::string gl_version;
  std::string capture_mode = "none"; // none | visualizer | playback | mic
  std::string capture_reason;
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  double display_hz = 0.0;
  double final_scale = 1.0;
  std::uint64_t presets_loaded = 0;
  std::uint64_t capture_callbacks = 0; // Capture blocks delivered while frames were measured.
  std::uint64_t overrun_dropped_frames = 0;
  std::uint64_t stale_dropped_frames = 0;
};

class Selftest {
public:
  // Frames left out of the timing statistics while shaders compile and capture starts.
  static constexpr std::uint32_t kWarmupFrames = 30;
  static constexpr std::uint32_t kSampleEvery = 30;
  // A frame slower than 1.5 of these counts the display refreshes it missed against 60 FPS.
  static constexpr double kTargetFrameSeconds = 1.0 / 60.0;
  // A sample pixel is black when no channel exceeds this.
  static constexpr std::uint8_t kBlackLevel = 8;
  // A visual the script just changed to may start dark: black samples this soon after are counted
  // apart and do not fail the run.
  static constexpr double kSettleSeconds = 1.0;

  explicit Selftest(SelftestOptions options);

  [[nodiscard]] const SelftestOptions& options() const {
    return options_;
  }

  // Applies the scripted input due before the next frame: show the controls, open the mood sheet,
  // Settings, and the library one after the other, toggle the engine twice when
  // `can_toggle_engine` is true (ProjectM -> Native -> ProjectM), then hide the controls. The
  // screen open after the input times the next add_frame().
  desktop::HostRequest before_frame(desktop::DesktopController& controller,
                                    bool can_toggle_engine = false);
  [[nodiscard]] bool wants_pixel_sample() const;
  // RGBA8 pixels of the visualization, without the overlay.
  void add_pixel_sample(std::span<const std::uint8_t> rgba);
  // One render-thread read of the capture ring; an empty span is an underrun.
  void add_audio(std::span<const float> interleaved, std::uint32_t channels);
  void add_spectrum(float rms, bool beat);
  // `interval_seconds` is present to present; `render_ms` is the CPU and GPU work of the frame.
  void add_frame(double interval_seconds, double render_ms, bool overlay_visible);
  // True for the frame that opens the measured window, so the host can snapshot its counters.
  [[nodiscard]] bool measurement_starts() const {
    return frames_ == kWarmupFrames;
  }
  [[nodiscard]] bool finished() const;

  [[nodiscard]] std::uint64_t frames() const {
    return frames_;
  }
  // Failures the device can judge by itself. FPS and audio gates belong to `./x hw phone`, whose
  // thresholds can change without a new APK.
  [[nodiscard]] std::vector<std::string> failures(const std::string& error = {}) const;
  [[nodiscard]] std::string json(const SelftestDevice& device, const std::string& error = {}) const;

  // The screens the script opens, in report order; frames on any other screen are not split out.
  enum class Screen : std::uint8_t { Visual, Controls, Mood, Settings, Library, Count };

private:
  struct ScreenTimes {
    std::vector<double> interval_ms;
    std::uint64_t dropped_frames = 0;
  };

  [[nodiscard]] double progress() const;

  SelftestOptions options_;
  std::uint64_t frames_ = 0;
  double seconds_ = 0.0;
  int script_step_ = 0;
  std::optional<Screen> screen_ = Screen::Visual;
  std::array<ScreenTimes, static_cast<std::size_t>(Screen::Count)> screen_times_;

  std::vector<double> interval_ms_;
  std::vector<double> render_ms_;
  double measured_seconds_ = 0.0;
  std::uint64_t dropped_frames_ = 0;
  std::uint64_t overlay_visible_frames_ = 0;
  std::uint64_t overlay_hidden_frames_ = 0;
  // The measured frames with the overlay shown, counted in the totals above too.
  std::vector<double> overlay_interval_ms_;
  std::vector<double> overlay_render_ms_;
  std::uint64_t overlay_dropped_frames_ = 0;

  std::uint64_t audio_reads_ = 0;
  std::uint64_t underruns_ = 0;
  std::uint64_t audio_frames_ = 0;
  std::uint64_t nonzero_audio_frames_ = 0;
  std::uint64_t audio_sample_count_ = 0;
  double sum_squares_ = 0.0;
  double peak_ = 0.0;
  double max_spectrum_rms_ = 0.0;
  std::uint64_t beats_ = 0;

  std::uint32_t samples_ = 0;
  std::uint32_t non_black_samples_ = 0;
  std::uint64_t first_black_frame_ = 0;
  std::uint32_t settling_black_samples_ = 0;
  double settle_until_ = -1.0;
  double luma_sum_ = 0.0;
  double delta_sum_ = 0.0;
  double max_delta_ = 0.0;
  std::vector<float> previous_luma_;
};

} // namespace spectrae::hosts::android
