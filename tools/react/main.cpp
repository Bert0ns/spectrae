#include "adapters/engine_native/native_shader_engine.hpp"
#if SPECTRAE_HAS_PROJECTM
#include "adapters/engine_projectm/projectm_engine.hpp"
#endif
#include "adapters/render_gl/headless_egl.hpp"
#include "adapters/render_gl/image_buffer.hpp"
#include "adapters/render_gl/offscreen_framebuffer.hpp"
#include "core/audio_features.hpp"
#include "core/bass_shelf.hpp"
#include "core/clock.hpp"
#include "core/user_settings.hpp"
#include "ports/i_audio_source.hpp"
#include "ports/i_visualizer_engine.hpp"
#include "tools/react/react_analysis.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

using spectrae::adapters::engine_native::NativeShaderEngine;
using spectrae::adapters::render_gl::HeadlessEglContext;
using spectrae::adapters::render_gl::ImageBuffer;
using spectrae::adapters::render_gl::mean_abs_diff;
using spectrae::adapters::render_gl::OffscreenFramebuffer;
using spectrae::adapters::render_gl::write_png_file;
namespace react = spectrae::tools::react;

constexpr std::uint32_t kSampleRate = 48000;
constexpr std::uint32_t kChannels = 2;
constexpr std::size_t kSamplesPerFrame = (kSampleRate / 60) * kChannels;
constexpr std::size_t kFilmstripSamples = 10;
constexpr std::size_t kMaxBeatLagSearch = 4;
constexpr double kMinClickAvgMotion = 0.002;
constexpr double kMinClickMaxMotion = 0.02;

struct CliOptions {
  std::filesystem::path out_dir = "out/react";
  std::optional<std::filesystem::path> write_fixtures_dir;
  std::uint32_t frames = 300;
  std::uint32_t width = 160;
  std::uint32_t height = 90;
  std::string presets_csv = "native:spectrum_bars,native:radial_wave"
#if SPECTRAE_HAS_PROJECTM
                            ",milk:fixtures/presets/spectrae_beat_flash.milk"
#endif
      ;
  double min_motion_ratio = 5.0;
  std::size_t max_beat_lag = 2;
  int bass_reaction_percent = 100;
};

struct FixtureMetrics {
  std::string name;
  bool expect_active = true;
  double avg_luminance = 0.0;
  double avg_motion = 0.0;
  double max_motion = 0.0;
  double motion_ratio = 1.0;
  std::size_t all_black_frames = 0;
  std::size_t flat_frames = 0;
  std::size_t non_finite_metrics = 0;
  std::size_t audio_beats_detected = 0;
  std::vector<double> per_frame_motion;
  bool passed = true;
};

struct PresetReport {
  std::string preset_id;
  std::string filmstrip_path;
  std::vector<FixtureMetrics> fixtures;
  react::BeatLagResult beat_lag;
  bool beat_lag_ok = false;
  bool click_non_frozen_ok = false;
  bool ratios_ok = false;
  bool sanity_ok = false;
  bool passed = false;
};

std::vector<std::string> split_csv(std::string_view csv) {
  std::vector<std::string> items;
  std::size_t pos = 0;
  while (pos <= csv.size()) {
    const std::size_t comma = csv.find(',', pos);
    const std::string_view token =
        comma == std::string_view::npos ? csv.substr(pos) : csv.substr(pos, comma - pos);
    if (!token.empty()) {
      items.emplace_back(token);
    }
    if (comma == std::string_view::npos) {
      break;
    }
    pos = comma + 1;
  }
  return items;
}

std::string json_escape(std::string_view text) {
  std::string out;
  out.reserve(text.size() + 2);
  for (const char ch : text) {
    if (ch == '"' || ch == '\\') {
      out.push_back('\\');
    }
    out.push_back(ch);
  }
  return out;
}

bool parse_args(int argc, char** argv, CliOptions& opts) {
  for (int i = 1; i < argc; ++i) {
    const std::string_view arg = argv[i];
    auto next_val = [&](const char* flag) -> std::string_view {
      if (i + 1 >= argc) {
        throw std::invalid_argument(std::string("missing value for ") + flag);
      }
      return argv[++i];
    };
    if (arg == "--out-dir") {
      opts.out_dir = next_val("--out-dir");
    } else if (arg == "--write-fixtures") {
      opts.write_fixtures_dir = std::filesystem::path(next_val("--write-fixtures"));
    } else if (arg == "--frames") {
      opts.frames = static_cast<std::uint32_t>(std::stoul(std::string(next_val("--frames"))));
    } else if (arg == "--width") {
      opts.width = static_cast<std::uint32_t>(std::stoul(std::string(next_val("--width"))));
    } else if (arg == "--height") {
      opts.height = static_cast<std::uint32_t>(std::stoul(std::string(next_val("--height"))));
    } else if (arg == "--presets") {
      opts.presets_csv = std::string(next_val("--presets"));
    } else if (arg == "--min-motion-ratio") {
      opts.min_motion_ratio = std::stod(std::string(next_val("--min-motion-ratio")));
    } else if (arg == "--max-beat-lag") {
      opts.max_beat_lag =
          static_cast<std::size_t>(std::stoul(std::string(next_val("--max-beat-lag"))));
    } else if (arg == "--bass-reaction") {
      opts.bass_reaction_percent = std::stoi(std::string(next_val("--bass-reaction")));
    } else if (arg == "--help" || arg == "-h") {
      std::cout << "Usage: spectrae_react [--out-dir DIR] [--frames N] [--width W] [--height H]\n"
                   "                      [--presets CSV] [--write-fixtures DIR]\n"
                   "                      [--min-motion-ratio R] [--max-beat-lag N]\n"
                   "                      [--bass-reaction PERCENT]\n"
                   "Presets: native:<name>, or milk:<path> / <path>.milk (needs libprojectM)\n";
      return false;
    } else {
      throw std::invalid_argument("unknown argument: " + std::string(arg));
    }
  }
  if (opts.frames < 10 || opts.width < 16 || opts.height < 16) {
    throw std::invalid_argument("frames must be >= 10 and width/height >= 16");
  }
  if (opts.bass_reaction_percent < spectrae::core::kMinBassReactionPercent ||
      opts.bass_reaction_percent > spectrae::core::kMaxBassReactionPercent) {
    throw std::invalid_argument("bass reaction must be 0 to 200");
  }
  return true;
}

// "milk:<path>" and "<path>.milk" are MilkDrop presets rendered by ProjectMEngine (when built
// with libprojectM); every other id names a NativeShaderEngine preset.
bool is_milk_preset(std::string_view preset_id) {
  if (preset_id.starts_with("milk:")) {
    return true;
  }
  constexpr std::string_view kExt = ".milk";
  return preset_id.size() >= kExt.size() &&
         std::equal(kExt.begin(), kExt.end(), preset_id.end() - kExt.size(), [](char a, char b) {
           return std::tolower(static_cast<unsigned char>(b)) == a;
         });
}

spectrae::ports::PresetRef preset_ref(std::string_view preset_id) {
  if (!is_milk_preset(preset_id)) {
    return {std::string(preset_id), ""};
  }
  std::filesystem::path path(preset_id.starts_with("milk:") ? preset_id.substr(5) : preset_id);
  // Relative fixture paths also resolve from the source tree, so the tool runs from any directory.
  if (path.is_relative() && !std::filesystem::exists(path)) {
    path = std::filesystem::path(SPECTRAE_SOURCE_DIR) / path;
  }
  return {std::string(preset_id), path.string()};
}

std::unique_ptr<spectrae::ports::IVisualizerEngine> make_engine(std::string_view preset_id) {
  if (is_milk_preset(preset_id)) {
#if SPECTRAE_HAS_PROJECTM
    return std::make_unique<spectrae::adapters::engine_projectm::ProjectMEngine>();
#else
    throw std::invalid_argument("built without libprojectM, cannot render " +
                                std::string(preset_id));
#endif
  }
  return std::make_unique<NativeShaderEngine>();
}

FixtureMetrics run_fixture(HeadlessEglContext& ctx, OffscreenFramebuffer& fbo,
                           std::string_view preset_id, const react::FixtureSpec& spec,
                           const std::filesystem::path& wav_path, std::uint32_t frames,
                           int bass_reaction_percent, std::vector<ImageBuffer>* filmstrip_frames) {
  ctx.make_current();
  const std::unique_ptr<spectrae::ports::IVisualizerEngine> engine = make_engine(preset_id);
  if (!engine->load_preset(preset_ref(preset_id), {})) {
    throw std::runtime_error("failed to load preset: " + std::string(preset_id));
  }

  std::optional<spectrae::ports::WavFileSource> source =
      spectrae::ports::WavFileSource::open(wav_path);
  if (!source) {
    throw std::runtime_error("failed to open WAV fixture: " + wav_path.string());
  }

  std::vector<std::size_t> sample_indices;
  std::size_t next_sample = 0;
  if (filmstrip_frames != nullptr) {
    // Cap at 136 frames (0..135, stride 15) when frames >= 136 so 120 BPM beats (every 30 frames)
    // alternate between beat peaks and mid-beat troughs rather than aliasing.
    sample_indices =
        react::sample_even_indices(std::min<std::uint32_t>(frames, 136), kFilmstripSamples);
    filmstrip_frames->clear();
    filmstrip_frames->reserve(sample_indices.size());
  }

  spectrae::core::FixedStepClock clock(1.0 / 60.0);
  spectrae::core::AudioAnalyzer analyzer;
  // Same split as app::Director: an engine that scales bass itself gets the audio untouched.
  engine->set_bass_reaction_percent(bass_reaction_percent);
  const bool filter_audio = !engine->capabilities().handles_bass_reaction;
  spectrae::core::BassShelf bass_shelf;
  bass_shelf.set_format(kSampleRate, kChannels);
  bass_shelf.set_percent(bass_reaction_percent);
  std::array<float, kSamplesPerFrame> pcm{};

  FixtureMetrics metrics;
  metrics.name = spec.name;
  metrics.expect_active = spec.expect_active;
  metrics.per_frame_motion.resize(frames, 0.0);

  double lum_sum = 0.0;
  double motion_sum = 0.0;
  ImageBuffer prev_frame;

  for (std::uint32_t i = 0; i < frames; ++i) {
    pcm.fill(0.0F);
    (void)source->read(pcm);
    if (filter_audio) {
      bass_shelf.process(pcm);
    }

    const spectrae::core::AudioFrame audio_frame{pcm, kSampleRate, kChannels};
    const spectrae::core::SpectrumSnapshot& snap = analyzer.process(audio_frame);
    if (snap.beat_detected) {
      ++metrics.audio_beats_detected;
    }

    engine->submit_audio(audio_frame);
    engine->render_frame(clock.advance(), fbo.target());
    ImageBuffer current = fbo.read_pixels();

    const double lum = current.mean_luminance();
    if (!std::isfinite(lum)) {
      ++metrics.non_finite_metrics;
    } else {
      lum_sum += lum;
    }

    if (current.is_all_black()) {
      ++metrics.all_black_frames;
    }
    if (!current.has_nonzero_variance()) {
      ++metrics.flat_frames;
    }

    if (i > 0) {
      const double diff = mean_abs_diff(prev_frame, current);
      if (!std::isfinite(diff)) {
        ++metrics.non_finite_metrics;
      } else {
        metrics.per_frame_motion[i] = diff;
        motion_sum += diff;
        metrics.max_motion = std::max(metrics.max_motion, diff);
      }
    }

    if (filmstrip_frames != nullptr && next_sample < sample_indices.size() &&
        i == sample_indices[next_sample]) {
      filmstrip_frames->push_back(current);
      ++next_sample;
    }

    prev_frame = std::move(current);
  }

  metrics.avg_luminance = lum_sum / static_cast<double>(frames);
  metrics.avg_motion = motion_sum / static_cast<double>(frames - 1);
  return metrics;
}

std::string format_metrics_json(const CliOptions& opts, const std::string& renderer,
                                const std::vector<PresetReport>& reports, bool overall_ok) {
  std::ostringstream os;
  os << "{\n";
  os << "  \"status\": \"" << (overall_ok ? "ok" : "fail") << "\",\n";
  os << "  \"renderer\": \"" << json_escape(renderer) << "\",\n";
  os << "  \"config\": {\n";
  os << "    \"frames\": " << opts.frames << ",\n";
  os << "    \"width\": " << opts.width << ",\n";
  os << "    \"height\": " << opts.height << ",\n";
  os << "    \"min_motion_ratio\": " << std::format("{:.6f}", opts.min_motion_ratio) << ",\n";
  os << "    \"max_beat_lag\": " << opts.max_beat_lag << ",\n";
  os << "    \"bass_reaction\": " << opts.bass_reaction_percent << "\n";
  os << "  },\n";
  os << "  \"presets\": [\n";
  for (std::size_t p = 0; p < reports.size(); ++p) {
    const PresetReport& pr = reports[p];
    os << "    {\n";
    os << "      \"id\": \"" << json_escape(pr.preset_id) << "\",\n";
    os << "      \"status\": \"" << (pr.passed ? "ok" : "fail") << "\",\n";
    os << "      \"filmstrip\": \"" << json_escape(pr.filmstrip_path) << "\",\n";
    os << "      \"best_beat_lag\": " << pr.beat_lag.best_lag << ",\n";
    os << "      \"best_beat_correlation\": " << std::format("{:.6f}", pr.beat_lag.best_correlation)
       << ",\n";
    os << "      \"beat_correlations\": [";
    for (std::size_t l = 0; l < pr.beat_lag.correlations.size(); ++l) {
      if (l > 0) {
        os << ", ";
      }
      os << std::format("{:.6f}", pr.beat_lag.correlations[l]);
    }
    os << "],\n";
    os << "      \"checks\": {\n";
    os << "        \"beat_lag_ok\": " << (pr.beat_lag_ok ? "true" : "false") << ",\n";
    os << "        \"click_non_frozen_ok\": " << (pr.click_non_frozen_ok ? "true" : "false")
       << ",\n";
    os << "        \"ratios_ok\": " << (pr.ratios_ok ? "true" : "false") << ",\n";
    os << "        \"sanity_ok\": " << (pr.sanity_ok ? "true" : "false") << "\n";
    os << "      },\n";
    os << "      \"fixtures\": [\n";
    for (std::size_t f = 0; f < pr.fixtures.size(); ++f) {
      const FixtureMetrics& fm = pr.fixtures[f];
      os << "        {\n";
      os << "          \"name\": \"" << json_escape(fm.name) << "\",\n";
      os << "          \"expect_active\": " << (fm.expect_active ? "true" : "false") << ",\n";
      os << "          \"avg_luminance\": " << std::format("{:.6f}", fm.avg_luminance) << ",\n";
      os << "          \"avg_motion\": " << std::format("{:.6f}", fm.avg_motion) << ",\n";
      os << "          \"max_motion\": " << std::format("{:.6f}", fm.max_motion) << ",\n";
      os << "          \"motion_ratio\": " << std::format("{:.6f}", fm.motion_ratio) << ",\n";
      os << "          \"all_black_frames\": " << fm.all_black_frames << ",\n";
      os << "          \"flat_frames\": " << fm.flat_frames << ",\n";
      os << "          \"non_finite_metrics\": " << fm.non_finite_metrics << ",\n";
      os << "          \"audio_beats_detected\": " << fm.audio_beats_detected << ",\n";
      os << "          \"passed\": " << (fm.passed ? "true" : "false") << "\n";
      os << "        }" << (f + 1 < pr.fixtures.size() ? "," : "") << "\n";
    }
    os << "      ]\n";
    os << "    }" << (p + 1 < reports.size() ? "," : "") << "\n";
  }
  os << "  ]\n";
  os << "}\n";
  return os.str();
}

} // namespace

int main(int argc, char** argv) {
  try {
    CliOptions opts;
    if (!parse_args(argc, argv, opts)) {
      return 0;
    }

    if (opts.write_fixtures_dir) {
      const auto paths = react::write_react_fixtures(*opts.write_fixtures_dir, opts.frames,
                                                     kSampleRate, kChannels);
      std::cout << "wrote " << paths.size() << " fixtures to " << opts.write_fixtures_dir->string()
                << '\n';
      return 0;
    }

    const std::vector<std::string> presets = split_csv(opts.presets_csv);
    if (presets.empty()) {
      throw std::invalid_argument("no presets specified");
    }

    std::filesystem::create_directories(opts.out_dir);
    const std::filesystem::path fixtures_dir = opts.out_dir / "fixtures";
    const std::vector<react::FixtureSpec> specs = react::default_fixture_specs();
    const std::vector<std::filesystem::path> fixture_paths =
        react::write_react_fixtures(fixtures_dir, opts.frames, kSampleRate, kChannels);

    HeadlessEglContext ctx;
    OffscreenFramebuffer fbo(opts.width, opts.height);
    const std::string renderer = ctx.renderer();

    std::vector<std::size_t> beat_frames;
    for (std::uint32_t f = 0; f < opts.frames; f += 30) {
      beat_frames.push_back(f);
    }

    bool overall_ok = true;
    std::vector<PresetReport> reports;
    reports.reserve(presets.size());

    for (const std::string& preset_id : presets) {
      PresetReport report;
      report.preset_id = preset_id;
      std::vector<ImageBuffer> filmstrip_frames;

      for (std::size_t i = 0; i < specs.size(); ++i) {
        std::vector<ImageBuffer>* capture =
            specs[i].name == "click_120bpm" ? &filmstrip_frames : nullptr;
        report.fixtures.push_back(run_fixture(ctx, fbo, preset_id, specs[i], fixture_paths[i],
                                              opts.frames, opts.bass_reaction_percent, capture));
      }

      const std::filesystem::path strip_path =
          opts.out_dir / ("filmstrip_" + react::slugify_preset(preset_id) + ".png");
      const ImageBuffer strip = react::stitch_horizontal_filmstrip(filmstrip_frames);
      if (!write_png_file(strip_path, strip)) {
        throw std::runtime_error("failed to write filmstrip PNG: " + strip_path.string());
      }
      report.filmstrip_path = strip_path.generic_string();

      double silence_motion = 0.0;
      const FixtureMetrics* click_metrics = nullptr;
      for (const FixtureMetrics& fm : report.fixtures) {
        if (fm.name == "silence") {
          silence_motion = fm.avg_motion;
        } else if (fm.name == "click_120bpm") {
          click_metrics = &fm;
        }
      }
      const double denom = std::max(silence_motion, 1e-4);

      report.sanity_ok = true;
      report.ratios_ok = true;
      for (FixtureMetrics& fm : report.fixtures) {
        fm.motion_ratio = fm.avg_motion / denom;
        const bool fixture_finite = fm.non_finite_metrics == 0;
        const bool fixture_non_black = fm.all_black_frames == 0;
        const bool fixture_ratio_ok = !fm.expect_active || fm.motion_ratio >= opts.min_motion_ratio;
        fm.passed = fixture_finite && fixture_non_black && fixture_ratio_ok;
        report.sanity_ok = report.sanity_ok && fixture_finite && fixture_non_black;
        report.ratios_ok = report.ratios_ok && fixture_ratio_ok;
      }

      if (click_metrics == nullptr) {
        throw std::runtime_error("missing click_120bpm fixture metrics");
      }
      report.click_non_frozen_ok = click_metrics->avg_motion > kMinClickAvgMotion &&
                                   click_metrics->max_motion > kMinClickMaxMotion;
      report.beat_lag = react::compute_best_beat_lag(click_metrics->per_frame_motion, beat_frames,
                                                     kMaxBeatLagSearch);
      report.beat_lag_ok = report.beat_lag.best_lag <= opts.max_beat_lag &&
                           report.beat_lag.best_correlation >= react::kMinBeatCorrelation;

      report.passed =
          report.sanity_ok && report.ratios_ok && report.click_non_frozen_ok && report.beat_lag_ok;
      overall_ok = overall_ok && report.passed;
      reports.push_back(std::move(report));
    }

    const std::filesystem::path metrics_path = opts.out_dir / "react_metrics.json";
    {
      std::ofstream out(metrics_path);
      if (!out) {
        throw std::runtime_error("failed to write metrics json: " + metrics_path.string());
      }
      out << format_metrics_json(opts, renderer, reports, overall_ok);
    }

    std::cout << "spectrae_react: " << (overall_ok ? "ok" : "fail") << " renderer=" << renderer
              << '\n';
    for (const PresetReport& pr : reports) {
      std::cout << "  " << pr.preset_id << ": " << (pr.passed ? "ok" : "fail")
                << " lag=" << pr.beat_lag.best_lag
                << " corr=" << std::format("{:.3f}", pr.beat_lag.best_correlation) << '\n';
    }
    return overall_ok ? 0 : 1;
  } catch (const std::exception& ex) {
    std::cerr << "spectrae_react error: " << ex.what() << '\n';
    return 1;
  }
}
