// spectrae_triage: renders every .milk preset in a directory headlessly through ProjectMEngine and
// writes a tiered manifest.json (see tools/triage/triage.hpp and docs/design.md).
//
// Frame time comes from ports::FixedClock and audio from ports::MemoryAudioSource, so pixels and
// manifest.json are reproducible. Tiers come from those pixels and the preset's static complexity
// score. --flashes adds a longer pass for pack candidates (see tools/triage/flash.hpp).
// Render-thread CPU times go only to the advisory --timings-out file.

#include "adapters/engine_projectm/projectm_engine.hpp"
#include "adapters/render_gl/headless_egl.hpp"
#include "adapters/render_gl/image_buffer.hpp"
#include "adapters/render_gl/offscreen_framebuffer.hpp"
#include "core/wav.hpp"
#include "ports/i_audio_source.hpp"
#include "ports/i_clock.hpp"
#include "tools/triage/flash.hpp"
#include "tools/triage/thumbnail.hpp"
#include "tools/triage/triage.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace {

namespace fs = std::filesystem;
namespace triage = spectrae::tools::triage;
using spectrae::adapters::engine_projectm::ProjectMConfig;
using spectrae::adapters::engine_projectm::ProjectMEngine;
using spectrae::adapters::render_gl::HeadlessEglContext;
using spectrae::adapters::render_gl::ImageBuffer;
using spectrae::adapters::render_gl::OffscreenFramebuffer;

constexpr std::uint32_t kSampleRate = 48000;
constexpr std::uint32_t kChannels = 2;
constexpr std::size_t kSamplesPerFrame = (kSampleRate / 60) * kChannels;
constexpr std::uint32_t kFlashFrames = 720; // 12 seconds at 60 FPS.

struct CliOptions {
  fs::path presets_dir;
  fs::path textures_dir;
  fs::path out = "manifest.json";
  fs::path timings_out;
  std::size_t limit = 0;
  std::uint64_t seed = 1;
  std::uint32_t frames = 30;
  std::uint32_t width = 160;
  std::uint32_t height = 90;
  bool flashes = false;
  triage::Thresholds thresholds;
};

constexpr std::string_view kUsage =
    "Usage: spectrae_triage --presets-dir DIR [--textures-dir DIR] [--out FILE]\n"
    "                       [--timings-out FILE] [--limit N] [--seed S] [--frames F]\n"
    "                       [--width W] [--height H] [--tv-max-complexity N]\n"
    "                       [--max-luminance L] [--flashes]\n"
    "--flashes also measures the flashes per second of tv-safe presets, the pack candidates\n";

// Digits only: std::stoull would accept "-1" and wrap it to UINT64_MAX.
std::uint64_t parse_unsigned(std::string_view name, const std::string& text, std::uint64_t max) {
  std::uint64_t value = 0;
  const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
  if (text.empty() || ec != std::errc{} || ptr != text.data() + text.size() || value > max) {
    throw std::invalid_argument(std::string(name) + " must be an integer in [0, " +
                                std::to_string(max) + "], got '" + text + "'");
  }
  return value;
}

double parse_fraction(std::string_view name, const std::string& text) {
  double value = 0.0;
  const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
  if (text.empty() || ec != std::errc{} || ptr != text.data() + text.size() ||
      !std::isfinite(value) || value < 0.0 || value > 1.0) {
    throw std::invalid_argument(std::string(name) + " must be a number in [0, 1], got '" + text +
                                "'");
  }
  return value;
}

bool parse_args(int argc, char** argv, CliOptions& opts) {
  for (int i = 1; i < argc; ++i) {
    const std::string_view arg = argv[i];
    auto value = [&]() -> std::string {
      if (i + 1 >= argc) {
        throw std::invalid_argument("missing value for " + std::string(arg));
      }
      return argv[++i];
    };
    if (arg == "--presets-dir") {
      opts.presets_dir = value();
    } else if (arg == "--textures-dir") {
      opts.textures_dir = value();
    } else if (arg == "--out") {
      opts.out = value();
    } else if (arg == "--timings-out") {
      opts.timings_out = value();
    } else if (arg == "--limit") {
      opts.limit = static_cast<std::size_t>(parse_unsigned(arg, value(), SIZE_MAX));
    } else if (arg == "--seed") {
      opts.seed = parse_unsigned(arg, value(), UINT64_MAX);
    } else if (arg == "--frames") {
      opts.frames = static_cast<std::uint32_t>(parse_unsigned(arg, value(), 100000));
    } else if (arg == "--width") {
      opts.width = static_cast<std::uint32_t>(parse_unsigned(arg, value(), 8192));
    } else if (arg == "--height") {
      opts.height = static_cast<std::uint32_t>(parse_unsigned(arg, value(), 8192));
    } else if (arg == "--tv-max-complexity") {
      opts.thresholds.tv_max_complexity =
          static_cast<std::uint32_t>(parse_unsigned(arg, value(), UINT32_MAX));
    } else if (arg == "--max-luminance") {
      opts.thresholds.max_mean_luminance = parse_fraction(arg, value());
    } else if (arg == "--flashes") {
      opts.flashes = true;
    } else if (arg == "--help" || arg == "-h") {
      std::cout << kUsage;
      return false;
    } else {
      throw std::invalid_argument("unknown argument: " + std::string(arg));
    }
  }
  if (opts.presets_dir.empty() || !fs::is_directory(opts.presets_dir)) {
    throw std::invalid_argument("--presets-dir must name a directory");
  }
  if (opts.frames < 2 || opts.width < 16 || opts.height < 16) {
    throw std::invalid_argument("frames must be >= 2 and width/height >= 16");
  }
  return true;
}

std::string generic_utf8(const fs::path& path) {
  const std::u8string u8 = path.generic_u8string();
  return {u8.begin(), u8.end()};
}

std::vector<std::string> find_presets(const fs::path& root) {
  std::vector<std::string> paths;
  for (const fs::directory_entry& entry : fs::recursive_directory_iterator(root)) {
    std::string ext = entry.path().extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (entry.is_regular_file() && ext == ".milk") {
      paths.push_back(generic_utf8(entry.path().lexically_relative(root)));
    }
  }
  return paths;
}

double thread_cpu_ms() {
  timespec ts{};
  clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
  return static_cast<double>(ts.tv_sec) * 1e3 + static_cast<double>(ts.tv_nsec) * 1e-6;
}

std::string read_text(const fs::path& file) {
  std::ifstream in(file, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

ProjectMConfig engine_config(const CliOptions& opts) {
  ProjectMConfig config;
  if (!opts.textures_dir.empty()) {
    config.texture_search_paths.push_back(opts.textures_dir.string());
  }
  return config;
}

// Renders one preset in a fresh engine and framebuffer, so no state leaks between presets.
void measure(HeadlessEglContext& ctx, const CliOptions& opts, const spectrae::core::WavData& clicks,
             const fs::path& file, triage::ManifestEntry& entry) {
  triage::PresetMetrics& m = entry.metrics;
  m.complexity = triage::preset_complexity(read_text(file)).score;
  ctx.make_current();
  OffscreenFramebuffer fbo(opts.width, opts.height);
  ProjectMEngine engine(engine_config(opts));

  const double load_start = thread_cpu_ms();
  m.loaded = engine.load_preset({file.string(), file.string()}, {});
  entry.timings.load_ms = thread_cpu_ms() - load_start;
  if (!m.loaded) {
    return;
  }

  spectrae::ports::MemoryAudioSource audio(clicks, "click_120bpm");
  spectrae::ports::FixedClock clock;
  std::array<float, kSamplesPerFrame> pcm{};
  std::vector<double> render_ms;
  double luminance_sum = 0.0;
  double motion_sum = 0.0;
  ImageBuffer previous;
  try {
    for (std::uint32_t i = 0; i < opts.frames; ++i) {
      pcm.fill(0.0F);
      (void)audio.read(pcm);
      engine.submit_audio({pcm, kSampleRate, kChannels});
      const double frame_start = thread_cpu_ms();
      engine.render_frame(clock.tick(), fbo.target());
      // Reading back flushes the frame, so llvmpipe rasterizes it inside the measured span.
      ImageBuffer frame = fbo.read_pixels();
      // The first frame also pays for llvmpipe's lazy shader compilation; leave it out.
      if (i > 0) {
        render_ms.push_back(thread_cpu_ms() - frame_start);
      }
      ++m.frames;

      const double luminance = frame.mean_luminance();
      if (std::isfinite(luminance)) {
        luminance_sum += luminance;
      } else {
        ++m.non_finite_metrics;
      }
      m.black_frames += frame.is_all_black() ? 1 : 0;
      m.flat_frames += frame.has_nonzero_variance() ? 0 : 1;
      if (i > 0) {
        const double motion = mean_abs_diff(previous, frame);
        if (std::isfinite(motion)) {
          motion_sum += motion;
        } else {
          ++m.non_finite_metrics;
        }
      }
      previous = std::move(frame);
    }
  } catch (const std::exception& ex) {
    m.render_error = ex.what();
  }
  entry.timings.median_render_ms = triage::median(std::move(render_ms));
  if (m.frames > 1) {
    m.avg_motion = motion_sum / static_cast<double>(m.frames - 1);
  }
  if (m.frames > 0) {
    m.mean_luminance = luminance_sum / static_cast<double>(m.frames);
  }
}

// The pass above ends after half a second, too early to see a preset flash to the beat. Returns
// nothing when rendering fails; the app then treats the preset as flashing.
std::optional<int> measure_flashes(const CliOptions& opts, const spectrae::core::WavData& music,
                                   const fs::path& file) try {
  OffscreenFramebuffer fbo(opts.width, opts.height);
  ProjectMEngine engine(engine_config(opts));
  if (!engine.load_preset({file.string(), file.string()}, {})) {
    return std::nullopt;
  }
  spectrae::ports::MemoryAudioSource audio(music, "thumbnail_music");
  spectrae::ports::FixedClock clock;
  std::array<float, kSamplesPerFrame> pcm{};
  triage::FlashMeter meter(opts.width, opts.height);
  for (std::uint32_t i = 0; i < kFlashFrames; ++i) {
    pcm.fill(0.0F);
    (void)audio.read(pcm);
    engine.submit_audio({pcm, kSampleRate, kChannels});
    engine.render_frame(clock.tick(), fbo.target());
    meter.add_frame(fbo.read_pixels().rgba);
  }
  return meter.flashes_per_second();
} catch (const std::exception& ex) {
  std::cout << "  flash measurement failed: " << ex.what() << '\n';
  return std::nullopt;
}

void write_file(const fs::path& path, const std::string& text) {
  if (path.has_parent_path()) {
    fs::create_directories(path.parent_path());
  }
  std::ofstream out(path, std::ios::binary);
  out << text;
  if (!out) {
    throw std::runtime_error("failed to write " + path.string());
  }
}

} // namespace

int main(int argc, char** argv) {
  try {
    CliOptions opts;
    if (!parse_args(argc, argv, opts)) {
      return 0;
    }
    const std::vector<std::string> selected =
        triage::select_sample(find_presets(opts.presets_dir), opts.limit, opts.seed);
    const spectrae::core::WavData clicks = spectrae::core::generate_click_track(
        {kSampleRate, kChannels, static_cast<double>(opts.frames) / 60.0}, 120.0);

    const spectrae::core::WavData music =
        opts.flashes
            ? triage::generate_thumbnail_music({kSampleRate, kChannels, kFlashFrames / 60.0})
            : spectrae::core::WavData{};

    // Must precede context creation. Tiny targets render faster without llvmpipe's rasterizer
    // threads, and its output does not depend on their count. A caller's setting wins.
    setenv("LP_NUM_THREADS", "0", 0);
    HeadlessEglContext ctx;
    std::cout << "spectrae_triage: " << selected.size() << " presets on " << ctx.renderer() << '\n';
    std::vector<triage::ManifestEntry> entries;
    entries.reserve(selected.size());
    for (const std::string& relative : selected) {
      triage::ManifestEntry entry = triage::make_entry(relative);
      const fs::path file =
          opts.presets_dir / fs::path(std::u8string(relative.begin(), relative.end()));
      measure(ctx, opts, clicks, file, entry);
      entry.result = triage::classify(entry.metrics, opts.thresholds);
      if (opts.flashes && entry.result.tier == triage::Tier::TvSafe) {
        entry.metrics.flashes_per_second = measure_flashes(opts, music, file);
      }
      std::cout << "  " << triage::tier_name(entry.result.tier) << ' ' << relative;
      if (entry.metrics.flashes_per_second) {
        std::cout << " (" << *entry.metrics.flashes_per_second << " flashes/s)";
      }
      if (!entry.result.reason.empty()) {
        std::cout << " (" << entry.result.reason << ')';
      }
      std::cout << '\n';
      entries.push_back(std::move(entry));
    }

    write_file(opts.out, triage::format_manifest_json(entries));
    if (!opts.timings_out.empty()) {
      write_file(opts.timings_out, triage::format_timings_json(entries));
    }
    return 0;
  } catch (const std::exception& ex) {
    std::cerr << "spectrae_triage error: " << ex.what() << '\n';
    return 1;
  }
}
