#pragma once

#include "hosts/desktop/desktop_controller.hpp"
#include "ui/ui_state.hpp"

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

inline constexpr int kSelftestSchema = 2;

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

// How long the render thread spent on each kind of work in one frame, as the host timed it.
struct FrameWork {
  double cpu_ms = 0.0;            // The whole frame up to the swap; the parts below are inside it.
  double swap_ms = 0.0;           // SDL_GL_SwapWindow, which also waits for vsync and the GPU.
  double input_ms = 0.0;          // The scripted input, without the preset loads it caused.
  double load_ms = 0.0;           // IVisualizerEngine::load_preset.
  double engine_ms = 0.0;         // IVisualizerEngine::render_frame.
  double overlay_ms = 0.0;        // Drawing the overlay, without the uploads.
  double upload_ms = 0.0;         // Turning thumbnails and the logo into textures.
  double probe_ms = 0.0;          // The selftest's own pixel readback.
  std::uint64_t preset_loads = 0; // Failed ones included.
  std::uint64_t image_uploads = 0;
  std::uint64_t images_decoded = 0; // Thumbnails the decoder thread handed over.
  // The state after the frame. A difference from the frame before is an event.
  ui::UiScreen screen = ui::UiScreen::None;
  std::uint64_t engine_switches = 0; // Running total.
  double scale = 1.0;                // Internal resolution.
};

// What can happen in a frame, in report order.
enum class FrameEvent : std::uint8_t {
  EngineSwitch, // A preset load that also changed the engine.
  PresetLoad,
  ScreenChange, // The overlay or a sheet opened, closed, or changed.
  Thumbnail,    // An image was handed over by the decoder thread or uploaded.
  ScaleChange,
  PixelProbe,
  Count
};

struct FrameAttribution {
  std::uint32_t events = 0; // Bit 1 << FrameEvent for each event of the frame.
  // The event with the longest measured work, if that is at least half of the interval. An event
  // that merely happened in a slow frame is not its cause.
  std::optional<FrameEvent> cause;
};

[[nodiscard]] FrameAttribution attribute_frame(const FrameWork& work, const FrameWork& previous,
                                               double interval_ms);

class Selftest {
public:
  // Frames left out of the timing statistics while shaders compile and capture starts.
  static constexpr std::uint32_t kWarmupFrames = 30;
  static constexpr std::uint32_t kSampleEvery = 30;
  // A frame slower than 1.5 of these counts the display refreshes it missed against 60 FPS.
  static constexpr double kTargetFrameSeconds = 1.0 / 60.0;
  // A sample pixel is black when no channel exceeds this.
  static constexpr std::uint8_t kBlackLevel = 8;
  // How many of the slowest measured frames the report details.
  static constexpr std::size_t kSlowFrames = 12;
  // A visual the script just changed to may start dark: black samples this soon after are counted
  // apart and do not fail the run.
  static constexpr double kSettleSeconds = 1.0;

  explicit Selftest(SelftestOptions options);

  [[nodiscard]] const SelftestOptions& options() const {
    return options_;
  }

  // Applies the scripted input due before the next frame: show the controls, open the mood sheet,
  // Settings, and the library one after the other, pick Spectrum bars there and leave it again
  // (ProjectM -> Native -> ProjectM), and hide the controls. The screen open after the input times
  // the next add_frame().
  void before_frame(desktop::DesktopController& controller);
  [[nodiscard]] bool wants_pixel_sample() const;
  // RGBA8 pixels of the visualization, without the overlay.
  void add_pixel_sample(std::span<const std::uint8_t> rgba);
  // One render-thread read of the capture ring; an empty span is an underrun.
  void add_audio(std::span<const float> interleaved, std::uint32_t channels);
  void add_spectrum(float rms, bool beat);
  // `interval_seconds` is present to present and `work` what the render thread did in it;
  // `render_ms` is the CPU and GPU work of the frame.
  void add_frame(double interval_seconds, double render_ms, bool overlay_visible,
                 const FrameWork& work = {});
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

  struct SlowFrame {
    std::uint64_t frame = 0;
    double interval_ms = 0.0;
    double render_ms = 0.0;
    FrameWork work;
    FrameAttribution attribution;
    std::uint32_t previous_events = 0; // The GPU can stall a frame after the work that caused it.
  };

  [[nodiscard]] double progress() const;
  void add_slow_frame(const SlowFrame& frame);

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

  FrameWork previous_work_;
  std::uint32_t previous_events_ = 0;
  std::vector<SlowFrame> slow_frames_; // The kSlowFrames slowest, unordered.
  // By FrameEvent, and last those without a cause.
  std::array<std::uint64_t, static_cast<std::size_t>(FrameEvent::Count) + 1> dropped_by_cause_{};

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
