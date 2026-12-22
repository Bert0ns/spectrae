#include "hosts/android/selftest.hpp"

#include "hosts/desktop/host_support.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <sstream>
#include <utility>

namespace spectrae::hosts::android {
namespace {

constexpr std::uint32_t kMinFrames = 2 * Selftest::kWarmupFrames;
constexpr std::uint32_t kMaxFrames = 100'000;
constexpr double kMaxSeconds = 600.0;
constexpr double kMaxHoldSeconds = 60.0;
// Samples that differ by less than this mean luminance (0..1) look frozen.
constexpr double kFrozenDelta = 1e-4;

template <typename Number>
bool parse_number(std::string_view text, Number min, Number max, Number& out) {
  Number value{};
  const char* end = text.data() + text.size();
  const auto result = std::from_chars(text.data(), end, value);
  if (result.ec != std::errc{} || result.ptr != end || !(value >= min && value <= max)) {
    return false;
  }
  out = value;
  return true;
}

// libc++ in NDK 27 has no floating-point from_chars.
bool parse_seconds(const std::string& text, double max, double& out) {
  std::istringstream in(text);
  double value = 0.0;
  if (!(in >> value) || !in.eof() || !(value >= 0.0 && value <= max)) {
    return false;
  }
  out = value;
  return true;
}

double ratio(double part, double whole) {
  return whole > 0.0 ? part / whole : 0.0;
}

constexpr std::array<std::string_view, static_cast<std::size_t>(Selftest::Screen::Count)>
    kScreenNames{"visual", "controls", "mood", "settings", "library"};

std::optional<Selftest::Screen> scripted_screen(ui::UiScreen screen) {
  switch (screen) {
  case ui::UiScreen::None:
    return Selftest::Screen::Visual;
  case ui::UiScreen::Controls:
    return Selftest::Screen::Controls;
  case ui::UiScreen::Mood:
    return Selftest::Screen::Mood;
  case ui::UiScreen::Settings:
    return Selftest::Screen::Settings;
  case ui::UiScreen::Library:
    return Selftest::Screen::Library;
  default:
    return std::nullopt;
  }
}

std::string_view screen_name(ui::UiScreen screen) {
  const std::optional<Selftest::Screen> scripted = scripted_screen(screen);
  return scripted ? kScreenNames[static_cast<std::size_t>(*scripted)] : "other";
}

// By FrameEvent, then the name for a frame no event explains.
constexpr std::array<std::string_view, static_cast<std::size_t>(FrameEvent::Count) + 1> kCauseNames{
    "engine_switch", "preset_load", "screen_change", "thumbnail",
    "scale_change",  "pixel_probe", "none"};

std::size_t cause_index(const FrameAttribution& attribution) {
  return static_cast<std::size_t>(attribution.cause.value_or(FrameEvent::Count));
}

std::string event_list(std::uint32_t events) {
  std::string out;
  for (std::size_t i = 0; i < static_cast<std::size_t>(FrameEvent::Count); ++i) {
    if ((events >> i & 1U) != 0U) {
      out += (out.empty() ? "" : ", ") + desktop::json_string(kCauseNames[i]);
    }
  }
  return "[" + out + "]";
}

} // namespace

FrameAttribution attribute_frame(const FrameWork& work, const FrameWork& previous,
                                 double interval_ms) {
  struct Event {
    bool happened;
    double ms;
  };
  const bool switched = work.engine_switches != previous.engine_switches;
  const std::array<Event, static_cast<std::size_t>(FrameEvent::Count)> events{{
      {switched, work.load_ms},
      {!switched && work.preset_loads > 0U, work.load_ms},
      {work.screen != previous.screen, work.input_ms + work.overlay_ms},
      {work.image_uploads > 0U || work.images_decoded > 0U, work.upload_ms},
      // The engine resizes its targets inside render_frame.
      {work.scale != previous.scale, work.engine_ms},
      {work.probe_ms > 0.0, work.probe_ms},
  }};
  FrameAttribution out;
  double longest = 0.0;
  for (std::size_t i = 0; i < events.size(); ++i) {
    if (!events[i].happened) {
      continue;
    }
    out.events |= 1U << i;
    if (events[i].ms > longest) {
      longest = events[i].ms;
      if (longest >= 0.5 * interval_ms) {
        out.cause = static_cast<FrameEvent>(i);
      }
    }
  }
  return out;
}

SelftestArgs parse_selftest_args(std::span<const char* const> argv) {
  SelftestArgs args;
  for (std::size_t i = 1; i < argv.size(); ++i) {
    args.enabled = args.enabled || std::string_view(argv[i]) == "--selftest";
  }
  if (!args.enabled) {
    return args;
  }
  SelftestOptions& options = args.options;
  for (std::size_t i = 1; i < argv.size() && args.error.empty(); ++i) {
    const std::string_view flag = argv[i];
    if (flag == "--selftest") {
      continue;
    }
    if (i + 1 >= argv.size()) {
      args.error = "missing value for " + std::string(flag);
      break;
    }
    const std::string value = argv[++i];
    bool ok = true;
    if (flag == "--frames") {
      ok = parse_number(value, kMinFrames, kMaxFrames, options.frames);
    } else if (flag == "--seconds") {
      ok = parse_seconds(value, kMaxSeconds, options.seconds);
    } else if (flag == "--hold") {
      ok = parse_seconds(value, kMaxHoldSeconds, options.hold_seconds);
    } else if (flag == "--engine") {
      ok = value == "auto" || value == "projectm" || value == "native";
      options.engine = value;
    } else if (flag == "--audio") {
      // Playback capture needs a consent tap, so an unattended run cannot use it.
      ok = value == "visualizer" || value == "mic";
      options.audio = value;
    } else if (flag == "--run-id") {
      options.run_id = value;
    } else if (flag == "--out") {
      options.out_path = value;
    } else {
      args.error = "unknown selftest argument " + std::string(flag);
      break;
    }
    if (!ok) {
      args.error = "bad value for " + std::string(flag) + ": " + value;
    }
  }
  if (args.error.empty() && options.out_path.empty()) {
    args.error = "--selftest needs --out";
  }
  return args;
}

Selftest::Selftest(SelftestOptions options) : options_(std::move(options)) {}

double Selftest::progress() const {
  const double by_frames = ratio(static_cast<double>(frames_), options_.frames);
  const double by_time = options_.seconds > 0.0 ? seconds_ / options_.seconds : 1.0;
  return std::min(by_frames, by_time);
}

void Selftest::before_frame(desktop::DesktopController& controller) {
  using desktop::Key;
  const double at = progress();
  if (script_step_ == 0 && at >= 1.0 / 6.0) {
    controller.handle_key(Key::H);
    controller.handle_key(Key::Right);
    settle_until_ = seconds_ + kSettleSeconds;
    ++script_step_;
  } else if (script_step_ == 1 && at >= 1.0 / 4.0) {
    controller.handle_key(Key::M);
    ++script_step_;
  } else if (script_step_ == 2 && at >= 1.0 / 3.0) {
    controller.handle_key(Key::Escape); // Back to the controls.
    controller.handle_key(Key::S);
    ++script_step_;
  } else if (script_step_ == 3 && at >= 5.0 / 12.0) {
    controller.handle_key(Key::Escape);
    ++script_step_;
  } else if (script_step_ == 4 && at >= 0.5) {
    controller.handle_key(Key::D);
    controller.handle_key(Key::V);
    ++script_step_;
  } else if (script_step_ == 5 && at >= 7.0 / 12.0) {
    // Picking a visual closes the library.
    controller.dispatch(ui::UiAction::SelectPreset,
                        {.visual_id = std::string(desktop::kSpectrumBarsId)});
    if (controller.state().screen == ui::UiScreen::Library) { // Nothing to pick from.
      controller.handle_key(Key::Escape);
    } else {
      settle_until_ = seconds_ + kSettleSeconds;
    }
    ++script_step_;
  } else if (script_step_ == 6 && at >= 2.0 / 3.0) {
    const bool bars = controller.state().visual_id == desktop::kSpectrumBarsId;
    controller.handle_key(Key::Escape); // Hides the controls.
    controller.handle_key(Key::L);
    if (bars) {
      controller.handle_key(Key::Right); // To a preset again.
      settle_until_ = seconds_ + kSettleSeconds;
    }
    ++script_step_;
  }
  screen_ = scripted_screen(controller.state().screen);
}

bool Selftest::wants_pixel_sample() const {
  return frames_ >= kWarmupFrames && frames_ % kSampleEvery == 0;
}

void Selftest::add_pixel_sample(std::span<const std::uint8_t> rgba) {
  const std::size_t pixels = rgba.size() / 4;
  if (pixels == 0) {
    return;
  }
  std::vector<float> luma(pixels);
  bool non_black = false;
  double sum = 0.0;
  for (std::size_t i = 0; i < pixels; ++i) {
    const std::uint8_t r = rgba[i * 4];
    const std::uint8_t g = rgba[i * 4 + 1];
    const std::uint8_t b = rgba[i * 4 + 2];
    non_black = non_black || std::max({r, g, b}) > kBlackLevel;
    luma[i] = (0.2126F * static_cast<float>(r) + 0.7152F * static_cast<float>(g) +
               0.0722F * static_cast<float>(b)) /
              255.0F;
    sum += luma[i];
  }
  if (!non_black && seconds_ < settle_until_) {
    ++settling_black_samples_; // Judged by the samples after it instead.
  } else if (!non_black && non_black_samples_ + settling_black_samples_ == samples_) {
    first_black_frame_ = frames_;
  }
  ++samples_;
  non_black_samples_ += non_black ? 1U : 0U;
  luma_sum_ += sum / static_cast<double>(pixels);
  if (previous_luma_.size() == pixels) {
    double delta = 0.0;
    for (std::size_t i = 0; i < pixels; ++i) {
      delta += std::abs(luma[i] - previous_luma_[i]);
    }
    delta /= static_cast<double>(pixels);
    delta_sum_ += delta;
    max_delta_ = std::max(max_delta_, delta);
  }
  previous_luma_ = std::move(luma);
}

void Selftest::add_audio(std::span<const float> interleaved, std::uint32_t channels) {
  ++audio_reads_;
  if (interleaved.empty() || channels == 0U) {
    ++underruns_;
    return;
  }
  for (std::size_t frame = 0; frame + channels <= interleaved.size(); frame += channels) {
    bool nonzero = false;
    for (std::size_t c = 0; c < channels; ++c) {
      const double value = interleaved[frame + c];
      nonzero = nonzero || value != 0.0;
      peak_ = std::max(peak_, std::abs(value));
      sum_squares_ += value * value;
    }
    ++audio_frames_;
    nonzero_audio_frames_ += nonzero ? 1U : 0U;
    audio_sample_count_ += channels;
  }
}

void Selftest::add_spectrum(float rms, bool beat) {
  max_spectrum_rms_ = std::max(max_spectrum_rms_, static_cast<double>(rms));
  beats_ += beat ? 1U : 0U;
}

void Selftest::add_slow_frame(const SlowFrame& frame) {
  if (slow_frames_.size() < kSlowFrames) {
    slow_frames_.push_back(frame);
    return;
  }
  const auto fastest =
      std::min_element(slow_frames_.begin(), slow_frames_.end(),
                       [](const auto& a, const auto& b) { return a.interval_ms < b.interval_ms; });
  if (frame.interval_ms > fastest->interval_ms) {
    *fastest = frame;
  }
}

void Selftest::add_frame(double interval_seconds, double render_ms, bool overlay_visible,
                         const FrameWork& work) {
  const FrameAttribution attribution =
      attribute_frame(work, previous_work_, interval_seconds * 1000.0);
  if (frames_ >= kWarmupFrames) {
    interval_ms_.push_back(interval_seconds * 1000.0);
    render_ms_.push_back(render_ms);
    measured_seconds_ += interval_seconds;
    std::uint64_t dropped = 0;
    if (interval_seconds > 1.5 * kTargetFrameSeconds) {
      dropped =
          static_cast<std::uint64_t>(std::llround(interval_seconds / kTargetFrameSeconds) - 1);
    }
    dropped_frames_ += dropped;
    dropped_by_cause_[cause_index(attribution)] += dropped;
    add_slow_frame({.frame = frames_,
                    .interval_ms = interval_seconds * 1000.0,
                    .render_ms = render_ms,
                    .work = work,
                    .attribution = attribution,
                    .previous_events = previous_events_});
    if (screen_) {
      ScreenTimes& times = screen_times_[static_cast<std::size_t>(*screen_)];
      times.interval_ms.push_back(interval_seconds * 1000.0);
      times.dropped_frames += dropped;
    }
    if (overlay_visible) {
      overlay_interval_ms_.push_back(interval_seconds * 1000.0);
      overlay_render_ms_.push_back(render_ms);
      overlay_dropped_frames_ += dropped;
    }
  }
  previous_work_ = work;
  previous_events_ = attribution.events;
  ++frames_;
  seconds_ += interval_seconds;
  ++(overlay_visible ? overlay_visible_frames_ : overlay_hidden_frames_);
}

bool Selftest::finished() const {
  return frames_ >= options_.frames && seconds_ >= options_.seconds;
}

std::vector<std::string> Selftest::failures(const std::string& error) const {
  std::vector<std::string> out;
  if (!error.empty()) {
    out.push_back(error);
  }
  if (!finished()) {
    out.push_back("run ended early after " + std::to_string(frames_) + " frames");
  }
  if (samples_ == 0U) {
    out.emplace_back("no frame was sampled");
  } else if (const auto black = samples_ - non_black_samples_ - settling_black_samples_;
             black > 0U) {
    out.push_back("all-black frames: " + std::to_string(black) + " of " + std::to_string(samples_) +
                  " samples, first at frame " + std::to_string(first_black_frame_));
  } else if (samples_ > 1U && max_delta_ < kFrozenDelta) {
    out.emplace_back("frozen output: sampled frames never changed");
  }
  if (finished() && (overlay_visible_frames_ == 0U || overlay_hidden_frames_ == 0U)) {
    out.emplace_back("the overlay was not both shown and hidden");
  }
  if (finished()) {
    std::string missing;
    for (std::size_t i = 0; i < screen_times_.size(); ++i) {
      if (screen_times_[i].interval_ms.empty()) {
        missing += (missing.empty() ? "" : ", ") + std::string(kScreenNames[i]);
      }
    }
    if (!missing.empty()) {
      out.push_back("screens never shown: " + missing);
    }
  }
  return out;
}

std::string Selftest::json(const SelftestDevice& device, const std::string& error) const {
  using desktop::json_number;
  using desktop::json_string;
  const desktop::FramePercentiles frame = desktop::frame_percentiles(interval_ms_);
  const desktop::FramePercentiles render = desktop::frame_percentiles(render_ms_);
  const std::vector<std::string> found = failures(error);
  const double samples = samples_;

  std::ostringstream os;
  const auto percentiles = [&](const desktop::FramePercentiles& p) {
    os << "{\"p50\": " << json_number(p.p50_ms) << ", \"p95\": " << json_number(p.p95_ms)
       << ", \"p99\": " << json_number(p.p99_ms) << "}";
  };
  os << "{\n";
  os << "  \"schema\": " << kSelftestSchema << ",\n";
  os << "  \"run_id\": " << json_string(options_.run_id) << ",\n";
  os << "  \"status\": " << json_string(found.empty() ? "pass" : "fail") << ",\n";
  os << "  \"engine\": " << json_string(device.engine) << ",\n";
  os << "  \"engine_switches\": " << device.engine_switches << ",\n";
  os << "  \"presets_loaded\": " << device.presets_loaded << ",\n";
  os << "  \"gl_renderer\": " << json_string(device.gl_renderer) << ",\n";
  os << "  \"gl_version\": " << json_string(device.gl_version) << ",\n";
  os << "  \"width\": " << device.width << ",\n";
  os << "  \"height\": " << device.height << ",\n";
  os << "  \"display_hz\": " << json_number(device.display_hz) << ",\n";
  os << "  \"final_scale\": " << json_number(device.final_scale) << ",\n";
  os << "  \"frames_requested\": " << options_.frames << ",\n";
  os << "  \"frames_rendered\": " << frames_ << ",\n";
  os << "  \"duration_s\": " << json_number(seconds_) << ",\n";
  os << "  \"fps\": "
     << json_number(ratio(static_cast<double>(interval_ms_.size()), measured_seconds_)) << ",\n";
  os << "  \"frame_ms\": ";
  percentiles(frame);
  os << ",\n  \"render_ms\": ";
  percentiles(render);
  os << ",\n  \"dropped_frames\": " << dropped_frames_ << ",\n";
  os << "  \"overlay\": {\"visible_frames\": " << overlay_visible_frames_
     << ", \"hidden_frames\": " << overlay_hidden_frames_
     << ", \"dropped_frames\": " << overlay_dropped_frames_ << ", \"frame_ms\": ";
  percentiles(desktop::frame_percentiles(overlay_interval_ms_));
  os << ", \"render_ms\": ";
  percentiles(desktop::frame_percentiles(overlay_render_ms_));
  os << "},\n";
  os << "  \"screens\": {";
  for (std::size_t i = 0; i < screen_times_.size(); ++i) {
    os << (i == 0 ? "" : ", ") << json_string(kScreenNames[i])
       << ": {\"frames\": " << screen_times_[i].interval_ms.size()
       << ", \"dropped_frames\": " << screen_times_[i].dropped_frames << ", \"frame_ms\": ";
    percentiles(desktop::frame_percentiles(screen_times_[i].interval_ms));
    os << "}";
  }
  os << "},\n";
  os << "  \"slow_frames\": {\"dropped_by_cause\": {";
  for (std::size_t i = 0; i < dropped_by_cause_.size(); ++i) {
    os << (i == 0 ? "" : ", ") << json_string(kCauseNames[i]) << ": " << dropped_by_cause_[i];
  }
  os << "}, \"slowest\": [";
  std::vector<SlowFrame> slowest = slow_frames_;
  std::sort(slowest.begin(), slowest.end(),
            [](const auto& a, const auto& b) { return a.interval_ms > b.interval_ms; });
  for (std::size_t i = 0; i < slowest.size(); ++i) {
    const SlowFrame& slow = slowest[i];
    const FrameWork& w = slow.work;
    os << (i == 0 ? "\n    " : ",\n    ") << "{\"frame\": " << slow.frame
       << ", \"frame_ms\": " << json_number(slow.interval_ms)
       << ", \"render_ms\": " << json_number(slow.render_ms)
       << ", \"cause\": " << json_string(kCauseNames[cause_index(slow.attribution)])
       << ", \"events\": " << event_list(slow.attribution.events)
       << ", \"previous_events\": " << event_list(slow.previous_events)
       << ", \"screen\": " << json_string(screen_name(w.screen))
       << ", \"scale\": " << json_number(w.scale) << ", \"preset_loads\": " << w.preset_loads
       << ", \"image_uploads\": " << w.image_uploads << ", \"images_decoded\": " << w.images_decoded
       << ", \"ms\": {\"cpu\": " << json_number(w.cpu_ms)
       << ", \"swap\": " << json_number(w.swap_ms) << ", \"input\": " << json_number(w.input_ms)
       << ", \"load\": " << json_number(w.load_ms) << ", \"engine\": " << json_number(w.engine_ms)
       << ", \"overlay\": " << json_number(w.overlay_ms)
       << ", \"upload\": " << json_number(w.upload_ms) << ", \"probe\": " << json_number(w.probe_ms)
       << "}}";
  }
  os << (slowest.empty() ? "" : "\n  ") << "]},\n";
  os << "  \"audio\": {\n";
  os << "    \"mode\": " << json_string(device.capture_mode) << ",\n";
  os << "    \"reason\": " << json_string(device.capture_reason) << ",\n";
  os << "    \"callbacks_per_second\": "
     << json_number(ratio(static_cast<double>(device.capture_callbacks), measured_seconds_))
     << ",\n";
  os << "    \"reads\": " << audio_reads_ << ",\n";
  os << "    \"underruns\": " << underruns_ << ",\n";
  os << "    \"frames\": " << audio_frames_ << ",\n";
  os << "    \"nonzero_frame_ratio\": "
     << json_number(
            ratio(static_cast<double>(nonzero_audio_frames_), static_cast<double>(audio_frames_)))
     << ",\n";
  os << "    \"peak\": " << json_number(peak_) << ",\n";
  os << "    \"rms\": "
     << json_number(std::sqrt(ratio(sum_squares_, static_cast<double>(audio_sample_count_))))
     << ",\n";
  os << "    \"max_spectrum_rms\": " << json_number(max_spectrum_rms_) << ",\n";
  os << "    \"beats\": " << beats_ << ",\n";
  os << "    \"overrun_dropped_frames\": " << device.overrun_dropped_frames << ",\n";
  os << "    \"stale_dropped_frames\": " << device.stale_dropped_frames << "\n";
  os << "  },\n";
  os << "  \"video\": {\"samples\": " << samples_
     << ", \"non_black_samples\": " << non_black_samples_
     << ", \"mean_luma\": " << json_number(ratio(luma_sum_, samples))
     << ", \"mean_delta\": " << json_number(ratio(delta_sum_, samples - 1.0))
     << ", \"max_delta\": " << json_number(max_delta_)
     << ", \"settling_black_samples\": " << settling_black_samples_ << "},\n";
  os << "  \"failures\": [";
  for (std::size_t i = 0; i < found.size(); ++i) {
    os << (i == 0 ? "" : ", ") << json_string(found[i]);
  }
  os << "]\n}\n";
  return os.str();
}

} // namespace spectrae::hosts::android
