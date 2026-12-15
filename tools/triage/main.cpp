// spectrae_triage: renders every .milk preset in a directory headlessly through ProjectMEngine and
// writes a tiered manifest.json (see tools/triage/triage.hpp and docs/design.md).
//
// Frame time comes from ports::FixedClock and audio from ports::MemoryAudioSource. Cost is the
// render thread's CPU time, with llvmpipe forced single-threaded so every GL draw runs on that
// thread: other processes on a busy machine barely move it, unlike wall time.

#include "adapters/engine_projectm/projectm_engine.hpp"
#include "adapters/render_gl/headless_egl.hpp"
#include "adapters/render_gl/image_buffer.hpp"
#include "core/wav.hpp"
#include "ports/i_audio_source.hpp"
#include "ports/i_clock.hpp"
#include "tools/triage/triage.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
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

struct CliOptions {
  fs::path presets_dir;
  fs::path textures_dir;
  fs::path out = "manifest.json";
  std::size_t limit = 0;
  std::uint64_t seed = 1;
  std::uint32_t frames = 30;
  std::uint32_t width = 160;
  std::uint32_t height = 90;
  triage::Thresholds thresholds;
};

constexpr std::string_view kUsage =
    "Usage: spectrae_triage --presets-dir DIR [--textures-dir DIR] [--out FILE]\n"
    "                       [--limit N] [--seed S] [--frames F] [--width W] [--height H]\n"
    "                       [--tv-budget-ms MS] [--desktop-budget-ms MS]\n";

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
    } else if (arg == "--limit") {
      opts.limit = std::stoull(value());
    } else if (arg == "--seed") {
      opts.seed = std::stoull(value());
    } else if (arg == "--frames") {
      opts.frames = static_cast<std::uint32_t>(std::stoul(value()));
    } else if (arg == "--width") {
      opts.width = static_cast<std::uint32_t>(std::stoul(value()));
    } else if (arg == "--height") {
      opts.height = static_cast<std::uint32_t>(std::stoul(value()));
    } else if (arg == "--tv-budget-ms") {
      opts.thresholds.tv_budget_ms = std::stod(value());
    } else if (arg == "--desktop-budget-ms") {
      opts.thresholds.desktop_budget_ms = std::stod(value());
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

// Renders one preset in a fresh engine and framebuffer, so no state leaks between presets.
triage::PresetMetrics measure(HeadlessEglContext& ctx, const CliOptions& opts,
                              const spectrae::core::WavData& clicks, const fs::path& file) {
  triage::PresetMetrics m;
  ctx.make_current();
  OffscreenFramebuffer fbo(opts.width, opts.height);
  ProjectMConfig config;
  if (!opts.textures_dir.empty()) {
    config.texture_search_paths.push_back(opts.textures_dir.string());
  }
  ProjectMEngine engine(config);

  const double load_start = thread_cpu_ms();
  m.loaded = engine.load_preset({file.string(), file.string()}, {});
  m.load_ms = thread_cpu_ms() - load_start;
  if (!m.loaded) {
    return m;
  }

  spectrae::ports::MemoryAudioSource audio(clicks, "click_120bpm");
  spectrae::ports::FixedClock clock;
  std::array<float, kSamplesPerFrame> pcm{};
  double render_ms_sum = 0.0;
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
        render_ms_sum += thread_cpu_ms() - frame_start;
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
  if (m.frames > 1) {
    m.avg_render_ms = render_ms_sum / static_cast<double>(m.frames - 1);
    m.avg_motion = motion_sum / static_cast<double>(m.frames - 1);
  }
  if (m.frames > 0) {
    m.mean_luminance = luminance_sum / static_cast<double>(m.frames);
  }
  return m;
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

    // Must precede context creation. llvmpipe's output does not depend on its thread count.
    setenv("LP_NUM_THREADS", "0", 1);
    HeadlessEglContext ctx;
    std::cout << "spectrae_triage: " << selected.size() << " presets on " << ctx.renderer() << '\n';
    std::vector<triage::ManifestEntry> entries;
    entries.reserve(selected.size());
    for (const std::string& relative : selected) {
      triage::ManifestEntry entry = triage::make_entry(relative);
      const fs::path file =
          opts.presets_dir / fs::path(std::u8string(relative.begin(), relative.end()));
      entry.metrics = measure(ctx, opts, clicks, file);
      entry.result = triage::classify(entry.metrics, opts.thresholds);
      std::cout << "  " << triage::tier_name(entry.result.tier) << ' ' << relative;
      if (!entry.result.reason.empty()) {
        std::cout << " (" << entry.result.reason << ')';
      }
      std::cout << '\n';
      entries.push_back(std::move(entry));
    }

    if (opts.out.has_parent_path()) {
      fs::create_directories(opts.out.parent_path());
    }
    std::ofstream out(opts.out, std::ios::binary);
    out << triage::format_manifest_json(entries);
    if (!out) {
      throw std::runtime_error("failed to write " + opts.out.string());
    }
    return 0;
  } catch (const std::exception& ex) {
    std::cerr << "spectrae_triage error: " << ex.what() << '\n';
    return 1;
  }
}
