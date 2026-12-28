#include "shell/host_support.hpp"

#include "core/wav.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <format>
#include <fstream>
#include <numeric>
#include <sstream>
#include <system_error>
#include <utility>

namespace spectrae::shell {

std::string json_string(std::string_view text) {
  std::string out = "\"";
  for (const char ch : text) {
    switch (ch) {
    case '"':
      out += "\\\"";
      break;
    case '\\':
      out += "\\\\";
      break;
    case '\n':
      out += "\\n";
      break;
    default:
      if (static_cast<unsigned char>(ch) < 0x20U) {
        out += std::format("\\u{:04x}", static_cast<unsigned>(static_cast<unsigned char>(ch)));
      } else {
        out.push_back(ch);
      }
    }
  }
  out.push_back('"');
  return out;
}

std::string json_number(double value) {
  return std::isfinite(value) ? std::format("{:.3f}", value) : "null";
}

std::optional<std::string> BuiltinPresetRepository::read_preset_text(std::string_view id) {
  for (const core::PresetMetadata& preset : presets_) {
    if (preset.id != id) {
      continue;
    }
    std::ifstream file(preset.path, std::ios::binary);
    if (!file) {
      return std::nullopt; // Native presets have no source file.
    }
    std::ostringstream text;
    text << file.rdbuf();
    return text.str();
  }
  return std::nullopt;
}

// Render tests measure avg_motion and flashes_per_second the way triage does.
core::PresetMetadata spectrum_bars_preset() {
  return {.id = std::string(kSpectrumBarsId),
          .name = "Spectrum bars",
          .path = std::string(kSpectrumBarsId),
          .tier = core::PresetTier::TvSafe,
          .avg_motion = 0.0033F,
          .thumbnail = "thumbnails/spectrum_bars.jpg", // In the preset pack.
          .flashes_per_second = 0.0F,
          .built_in = true};
}

std::vector<core::PresetMetadata> native_builtin_presets() {
  return {spectrum_bars_preset(), core::PresetMetadata{.id = "native:radial_wave",
                                                       .name = "Radial wave",
                                                       .path = "native:radial_wave",
                                                       .tier = core::PresetTier::TvSafe,
                                                       .avg_motion = 0.0038F,
                                                       .flashes_per_second = 1.0F,
                                                       .built_in = true}};
}

std::vector<core::PresetMetadata> milk_presets_in(const std::filesystem::path& dir) {
  std::vector<std::filesystem::path> files;
  std::error_code ec;
  for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
    std::string ext = entry.path().extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (entry.is_regular_file(ec) && ext == ".milk") {
      files.push_back(std::filesystem::absolute(entry.path(), ec));
    }
  }
  std::sort(files.begin(), files.end());
  std::vector<core::PresetMetadata> presets;
  presets.reserve(files.size());
  for (const std::filesystem::path& file : files) {
    const std::string stem = file.stem().string();
    presets.push_back(core::PresetMetadata{.id = "milk:" + stem,
                                           .name = stem,
                                           .path = file.string(),
                                           .tier = core::PresetTier::DesktopOnly});
  }
  return presets;
}

std::vector<core::PresetMetadata> PathResolvingRepository::list_presets() {
  std::vector<core::PresetMetadata> presets = inner_->list_presets();
  for (core::PresetMetadata& preset : presets) {
    const std::filesystem::path path(preset.path);
    if (!preset.path.empty() && path.is_relative()) {
      preset.path = (base_dir_ / path).lexically_normal().string();
    }
  }
  return presets;
}

std::optional<std::filesystem::path> bundled_manifest(const std::filesystem::path& exe_dir) {
  const std::filesystem::path manifest = exe_dir / "presets" / "manifest.json";
  std::error_code ec;
  if (exe_dir.empty() || !std::filesystem::is_regular_file(manifest, ec)) {
    return std::nullopt;
  }
  return manifest;
}

std::size_t LoopingAudioSource::read(std::span<float> out) {
  std::size_t total = 0;
  // Two passes cover a request that straddles the end of the clip.
  for (int pass = 0; pass < 2 && total < out.size(); ++pass) {
    if (clip_->finished()) {
      clip_->rewind();
    }
    const std::size_t got = clip_->read(out.subspan(total));
    if (got == 0) {
      break;
    }
    total += got;
  }
  return total;
}

std::size_t MeteredAudioSource::read(std::span<float> out) {
  const std::size_t count = inner_.read(out);
  for (const float sample : out.first(count)) {
    nonzero_samples_ += sample != 0.0F ? 1U : 0U;
    peak_ = std::max(peak_, std::abs(sample));
  }
  samples_ += count;
  return count;
}

bool MeteredEngine::load_preset(const ports::PresetRef& preset,
                                const ports::Transition& transition) {
  const auto start = std::chrono::steady_clock::now();
  const bool loaded = inner_->load_preset(preset, transition);
  work_.load_ms += elapsed_ms(start);
  ++work_.preset_loads;
  return loaded;
}

void MeteredEngine::render_frame(const core::FrameTime& time, const ports::RenderTarget& target) {
  const auto start = std::chrono::steady_clock::now();
  inner_->render_frame(time, target);
  work_.render_ms += elapsed_ms(start);
}

double elapsed_ms(std::chrono::steady_clock::time_point start) {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
      .count();
}

core::WavData make_synthetic_audio(double duration_seconds) {
  const core::SignalFormat format{48000, 2, std::max(duration_seconds, 0.5)};
  core::WavData clicks = core::generate_click_track(format, 120.0, 0.8F);
  const core::WavData bass = core::generate_sine(format, 55.0, 0.35F);
  const std::size_t count = std::min(clicks.samples.size(), bass.samples.size());
  for (std::size_t i = 0; i < count; ++i) {
    clicks.samples[i] = std::clamp(clicks.samples[i] + bass.samples[i], -1.0F, 1.0F);
  }
  return clicks;
}

DemoAudioSource::DemoAudioSource(ports::IAudioSource* live, double clip_seconds)
    : live_(live), clip_(std::make_unique<ports::MemoryAudioSource>(
                       make_synthetic_audio(clip_seconds), "synthetic")) {}

void DemoAudioSource::set_live(ports::IAudioSource* live) {
  live_ = live;
}

void DemoAudioSource::set_demo(bool enabled) {
  demo_ = enabled;
}

ports::AudioSourceInfo DemoAudioSource::info() const {
  if (demo_ || live_ == nullptr) {
    return clip_.info();
  }
  return live_->info();
}

std::size_t DemoAudioSource::read(std::span<float> out) {
  if (demo_) {
    return clip_.read(out);
  }
  return live_ != nullptr ? live_->read(out) : 0U;
}

SteadyClock::SteadyClock() : SteadyClock(std::chrono::steady_clock::now()) {}

SteadyClock::SteadyClock(TimePoint start) : last_tick_(start) {}

core::FrameTime SteadyClock::tick() {
  return tick_at(std::chrono::steady_clock::now());
}

core::FrameTime SteadyClock::tick_at(TimePoint now) {
  const double delta =
      std::clamp(std::chrono::duration<double>(now - last_tick_).count(), 0.0, kMaxDeltaSeconds);
  last_tick_ = now;
  current_ = core::FrameTime{current_.seconds + delta, delta, current_.frame_index + 1};
  return current_;
}

void FrameCostTracker::add_gpu_sample(std::optional<double> gpu_ms) {
  if (gpu_ms && std::isfinite(*gpu_ms) && *gpu_ms >= 0.0) {
    gpu_ms_ = *gpu_ms;
  }
}

double FrameCostTracker::cost_ms(double cpu_ms) const {
  const double cpu = (std::isfinite(cpu_ms) && cpu_ms > 0.0) ? cpu_ms : 0.0;
  return std::max(cpu, gpu_ms_);
}

void FrameCostTracker::reset() {
  gpu_ms_ = 0.0;
}

double smoothed_fps(double fps, double delta_seconds) {
  // Two frames in the same tick would give a huge instantaneous rate; cap it.
  constexpr double kMaxInstantFps = 1000.0;
  return delta_seconds > 0.0 ? fps * 0.9 + std::min(1.0 / delta_seconds, kMaxInstantFps) * 0.1
                             : fps;
}

std::optional<std::size_t> GpuQueryRing::begin() {
  if (slots_ == 0 || active_ || issued_ - collected_ >= slots_) {
    return std::nullopt;
  }
  active_ = true;
  return static_cast<std::size_t>(issued_++ % slots_);
}

void GpuQueryRing::end() {
  active_ = false;
}

std::optional<std::size_t> GpuQueryRing::next_to_collect() const {
  // The open query has no result yet.
  const std::uint64_t closed = active_ ? issued_ - 1 : issued_;
  if (collected_ >= closed) {
    return std::nullopt;
  }
  return static_cast<std::size_t>(collected_ % slots_);
}

bool GpuQueryRing::collect() {
  if (!next_to_collect()) {
    return false;
  }
  return collected_++ >= discard_before_;
}

void GpuQueryRing::discard_in_flight() {
  discard_before_ = issued_;
}

FramePercentiles frame_percentiles(std::vector<double> frame_ms) {
  if (frame_ms.empty()) {
    return {};
  }
  std::sort(frame_ms.begin(), frame_ms.end());
  const auto rank = [&](double percentile) {
    const auto n = static_cast<double>(frame_ms.size());
    const auto index = static_cast<std::size_t>(std::ceil(percentile / 100.0 * n));
    return frame_ms[std::clamp<std::size_t>(index, 1, frame_ms.size()) - 1];
  };
  return {rank(50.0), rank(95.0), rank(99.0)};
}

bool evaluate_selftest(SelftestReport& report) {
  std::vector<std::string>& failures = report.failures;
  failures.clear();
  if (!report.error.empty()) {
    failures.push_back("aborted: " + report.error);
  }
  if (report.frames_rendered == 0 || report.frames_rendered != report.frames_requested) {
    failures.push_back(
        std::format("rendered {} of {} frames", report.frames_rendered, report.frames_requested));
  }
  if (report.presets_loaded == 0) {
    failures.push_back("no preset loaded");
  }
  const FramePercentiles& t = report.timing;
  for (const double ms : {t.p50_ms, t.p95_ms, t.p99_ms}) {
    if (!std::isfinite(ms) || ms < 0.0) {
      failures.push_back("non-finite or negative frame time");
      break;
    }
  }
  if (!std::isfinite(report.final_scale) || report.final_scale <= 0.0 || report.final_scale > 1.0) {
    failures.push_back("internal scale out of (0, 1]");
  }
  if (report.non_black_frames != report.frames_rendered) {
    failures.push_back(
        std::format("{} all-black frames", report.frames_rendered - report.non_black_frames));
  }
  if (!report.starts_pure_fullscreen) {
    failures.push_back("did not start full screen with the overlay hidden");
  }
  if (!report.escape_quits_when_hidden) {
    failures.push_back("Esc with the overlay hidden did not quit");
  }
  if (report.frames_requested >= 6 &&
      (report.overlay_hidden_frames == 0 || report.overlay_visible_frames == 0)) {
    failures.push_back("overlay was not both hidden and shown");
  }
  if (report.overlay_drawn_frames != report.overlay_visible_frames) {
    failures.push_back("overlay drawn on a frame where it was hidden, or missing when shown");
  }
  return failures.empty();
}

std::string selftest_json(const SelftestReport& report) {
  std::ostringstream os;
  os << "{\n";
  os << "  \"status\": " << json_string(report.failures.empty() ? "pass" : "fail") << ",\n";
  os << "  \"version\": " << json_string(report.version) << ",\n";
  os << "  \"engine\": " << json_string(report.engine) << ",\n";
  os << "  \"renderer\": " << json_string(report.renderer) << ",\n";
  os << "  \"gl\": " << (report.gl ? "true" : "false") << ",\n";
  os << "  \"audio_source\": " << json_string(report.audio_source) << ",\n";
  os << "  \"width\": " << report.width << ",\n";
  os << "  \"height\": " << report.height << ",\n";
  os << "  \"frames_requested\": " << report.frames_requested << ",\n";
  os << "  \"frames_rendered\": " << report.frames_rendered << ",\n";
  os << "  \"presets_loaded\": " << report.presets_loaded << ",\n";
  os << "  \"p50_ms\": " << json_number(report.timing.p50_ms) << ",\n";
  os << "  \"p95_ms\": " << json_number(report.timing.p95_ms) << ",\n";
  os << "  \"p99_ms\": " << json_number(report.timing.p99_ms) << ",\n";
  os << "  \"final_scale\": " << json_number(report.final_scale) << ",\n";
  os << "  \"overlay_hidden_frames\": " << report.overlay_hidden_frames << ",\n";
  os << "  \"overlay_visible_frames\": " << report.overlay_visible_frames << ",\n";
  os << "  \"overlay_drawn_frames\": " << report.overlay_drawn_frames << ",\n";
  os << "  \"non_black_frames\": " << report.non_black_frames << ",\n";
  os << "  \"engine_switches\": " << report.engine_switches << ",\n";
  os << "  \"failures\": [";
  for (std::size_t i = 0; i < report.failures.size(); ++i) {
    os << (i == 0 ? "" : ", ") << json_string(report.failures[i]);
  }
  os << "],\n";
  os << "  \"error\": " << json_string(report.error) << "\n";
  os << "}\n";
  return os.str();
}

void WindowReport::add_frame(double interval_ms, double cpu_ms, std::optional<double> gpu) {
  if (++frames_rendered <= kWarmupFrames) {
    return;
  }
  frame_ms.push_back(interval_ms);
  tick_ms.push_back(cpu_ms);
  if (gpu) {
    gpu_ms.push_back(*gpu);
  }
}

std::string window_json(const WindowReport& report) {
  const double total_ms = std::accumulate(report.frame_ms.begin(), report.frame_ms.end(), 0.0);
  const double fps =
      total_ms > 0.0 ? 1000.0 * static_cast<double>(report.frame_ms.size()) / total_ms : 0.0;
  const double nonzero_ratio = report.audio_samples > 0
                                   ? static_cast<double>(report.audio_nonzero_samples) /
                                         static_cast<double>(report.audio_samples)
                                   : 0.0;
  std::ostringstream os;
  const auto percentiles = [&os](const char* name, const std::vector<double>& ms) {
    const FramePercentiles p = frame_percentiles(ms);
    os << "  \"" << name << "\": {\"samples\": " << ms.size()
       << ", \"p50\": " << json_number(p.p50_ms) << ", \"p95\": " << json_number(p.p95_ms)
       << ", \"p99\": " << json_number(p.p99_ms) << "},\n";
  };
  os << "{\n";
  os << "  \"engine\": " << json_string(report.engine) << ",\n";
  os << "  \"renderer\": " << json_string(report.renderer) << ",\n";
  os << "  \"gl_version\": " << json_string(report.gl_version) << ",\n";
  os << "  \"width\": " << report.width << ",\n";
  os << "  \"height\": " << report.height << ",\n";
  os << "  \"display_hz\": " << json_number(report.display_hz) << ",\n";
  os << "  \"frames_rendered\": " << report.frames_rendered << ",\n";
  os << "  \"fps\": " << json_number(fps) << ",\n";
  percentiles("frame_ms", report.frame_ms);
  percentiles("tick_ms", report.tick_ms);
  percentiles("gpu_ms", report.gpu_ms);
  os << "  \"min_scale\": " << json_number(report.min_scale) << ",\n";
  os << "  \"final_scale\": " << json_number(report.final_scale) << ",\n";
  os << "  \"presets_loaded\": " << report.presets_loaded << ",\n";
  os << "  \"engine_switches\": " << report.engine_switches << ",\n";
  os << "  \"overlay_visible_frames\": " << report.overlay_visible_frames << ",\n";
  os << "  \"audio\": {\"source\": " << json_string(report.audio_source)
     << ", \"banner\": " << json_string(report.audio_banner)
     << ", \"samples\": " << report.audio_samples
     << ", \"nonzero_ratio\": " << json_number(nonzero_ratio)
     << ", \"peak\": " << json_number(report.audio_peak)
     << ", \"max_spectrum_rms\": " << json_number(report.max_spectrum_rms)
     << ", \"beats\": " << report.beats << "},\n";
  os << "  \"video\": {\"samples\": " << report.video_samples
     << ", \"non_black_samples\": " << report.non_black_samples
     << ", \"max_motion\": " << json_number(report.max_motion) << "}\n";
  os << "}\n";
  return os.str();
}

} // namespace spectrae::shell
