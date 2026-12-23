// spectrae_framerate: renders .milk presets for the same time to the same music at several frame
// rates and compares each run with the 60 fps one; see docs/design.md.
//
// Many presets never repeat to the pixel, so it compares statistics of pictures taken at the
// same moments, 1/30 s apart, and measures how much those already move between 60 fps runs that
// start a part of a frame later with another random seed. Only a difference beyond that noise
// counts.
//
// Above 60 fps the engine shows a mix of its last two steps in some frames. A mix is softer than a
// step, which says nothing about the speed, so the comparison takes frames that show a step alone
// and the report lists the pictures of mixed frames apart, as "mixed".

#include "adapters/engine_projectm/projectm_engine.hpp"
#include "adapters/render_gl/headless_egl.hpp"
#include "adapters/render_gl/image_buffer.hpp"
#include "adapters/render_gl/offscreen_framebuffer.hpp"
#include "core/wav.hpp"
#include "tools/triage/flash.hpp"
#include "tools/triage/thumbnail.hpp"

#include <GLES3/gl3.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <span>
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

constexpr std::uint32_t kWidth = 160;
constexpr std::uint32_t kHeight = 90;
constexpr std::uint32_t kSampleRate = 48000;
constexpr std::uint32_t kChannels = 2;
constexpr int kReferenceFps = 60;
constexpr int kPicturesPerSecond = 30;
constexpr int kWarmupPictures = 2 * kPicturesPerSecond;
constexpr int kLongGap = 16; // Pictures, 0.53 s.
// Parts of a 60 fps frame by which the noise runs start late. Each also gets its own random seed,
// because a run that is one step ahead at a beat already draws other numbers there.
constexpr std::array<double, 3> kNoiseOffsets{0.0, 1.0 / 3.0, 0.5};
// Music before the first frame, so that the first step hears as much at any rate: libprojectM
// measures the loudness of all later sound against it.
constexpr double kLeadInSeconds = 1.0 / 60.0;
// A metric differs when it is off by more than this and by more than twice the noise.
constexpr double kTolerance = 0.15;

struct Options {
  fs::path presets_dir;
  fs::path textures_dir;
  fs::path out;
  fs::path pictures_dir;
  std::vector<int> rates{30, 120, 180};
  std::string filter;
  int seconds = 6;
  std::size_t shard = 0;
  std::size_t shards = 1;
};

enum Metric : std::size_t { kBrightness, kMotion, kTurnover, kDetail, kMetricCount };
constexpr std::array<std::string_view, kMetricCount> kMetricNames{"brightness", "motion",
                                                                  "turnover", "detail"};

struct Run {
  std::array<double, kMetricCount> metrics{};
  std::array<double, kMetricCount> mixed{}; // The same of frames between two steps.
  double frame_motion = 0.0;                // Between frames that follow each other.
  double repeated = 0.0;                    // Share of frames equal to the one before.
  double cost_ms = 0.0;                     // CPU time of a frame, rasterizer included.
  double worst_ms = 0.0;                    // 95th percentile of it.
  int flashes = 0;
};

double thread_ms() {
  timespec now{};
  clock_gettime(CLOCK_THREAD_CPUTIME_ID, &now);
  return static_cast<double>(now.tv_sec) * 1e3 + static_cast<double>(now.tv_nsec) * 1e-6;
}

double brightness(const ImageBuffer& image) {
  double sum = 0.0;
  for (std::size_t i = 0; i < image.rgba.size(); i += 4) {
    sum += image.rgba[i] + image.rgba[i + 1] + image.rgba[i + 2];
  }
  return sum / (255.0 * 3.0 * kWidth * kHeight);
}

double detail(const ImageBuffer& image) {
  double sum = 0.0;
  for (std::size_t y = 0; y + 1 < kHeight; ++y) {
    for (std::size_t x = 0; x + 1 < kWidth; ++x) {
      const std::size_t i = (y * kWidth + x) * 4;
      for (std::size_t c = 0; c < 3; ++c) {
        sum += std::abs(image.rgba[i + c] - image.rgba[i + 4 + c]) +
               std::abs(image.rgba[i + c] - image.rgba[i + kWidth * 4 + c]);
      }
    }
  }
  return sum / (255.0 * 6.0 * kWidth * kHeight);
}

std::array<double, kMetricCount> measure_pictures(std::span<const ImageBuffer> pictures) {
  std::array<double, kMetricCount> metrics{};
  double long_change = 0.0;
  const std::size_t last = pictures.size() - kLongGap;
  for (std::size_t i = kWarmupPictures; i < last; ++i) {
    metrics[kBrightness] += brightness(pictures[i]);
    metrics[kDetail] += detail(pictures[i]);
    metrics[kMotion] += mean_abs_diff(pictures[i], pictures[i + 1]);
    long_change += mean_abs_diff(pictures[i], pictures[i + kLongGap]);
  }
  const double count = static_cast<double>(last - kWarmupPictures);
  // How much of what half a second changes is already gone after 1/30 s: long trails make it small.
  metrics[kTurnover] = metrics[kMotion] / std::max(long_change, 1e-9);
  metrics[kBrightness] /= count;
  metrics[kDetail] /= count;
  metrics[kMotion] /= count;
  return metrics;
}

Run render(const Options& opts, const fs::path& preset, const spectrae::core::WavData& music,
           int fps, double offset_seconds, unsigned int seed_offset,
           const std::string& picture_stem) {
  OffscreenFramebuffer fbo(kWidth, kHeight);
  ProjectMConfig config;
  config.rng_seed += seed_offset;
  if (!opts.textures_dir.empty()) {
    config.texture_search_paths.push_back(opts.textures_dir.string());
  }
  ProjectMEngine engine(config);
  if (!engine.load_preset({preset.string(), preset.string()}, {})) {
    throw std::runtime_error("cannot load " + preset.string());
  }
  const std::span<const float> pcm(music.samples);
  const auto sample_at = [&](std::int64_t frame) {
    const double seconds = kLeadInSeconds + offset_seconds + static_cast<double>(frame) / fps;
    return std::min(static_cast<std::size_t>(std::llround(seconds * kSampleRate)) * kChannels,
                    pcm.size());
  };

  triage::FlashMeter meter(kWidth, kHeight, static_cast<std::uint32_t>(fps));
  // The first frame shows a step alone, so above 60 fps the ones a whole number of steps later do.
  const int stride = fps / kPicturesPerSecond;
  const int step_frame = fps > kReferenceFps ? 1 : 0;
  std::vector<ImageBuffer> pictures;
  std::vector<ImageBuffer> mixed_pictures;
  std::vector<double> costs;
  ImageBuffer previous;
  Run run;
  const int frames = fps * opts.seconds;
  int moving = 0;
  for (int i = 1; i <= frames; ++i) {
    const std::size_t begin = i == 1 ? 0 : sample_at(i - 1);
    engine.submit_audio({pcm.subspan(begin, sample_at(i) - begin), kSampleRate, kChannels});
    const double start = thread_ms();
    engine.render_frame(
        {offset_seconds + static_cast<double>(i) / fps, 1.0 / fps, static_cast<std::uint64_t>(i)},
        fbo.target());
    glFinish();
    if (i > fps) {
      costs.push_back(thread_ms() - start);
    }
    ImageBuffer image = fbo.read_pixels();
    meter.add_frame(image.rgba);
    if (i > 2 * fps) {
      const double diff = mean_abs_diff(previous, image);
      run.frame_motion += diff;
      run.repeated += diff == 0.0 ? 1.0 : 0.0;
      ++moving;
    }
    if (!picture_stem.empty() && i >= frames - 7) {
      spectrae::adapters::render_gl::write_png_file(
          opts.pictures_dir / std::format("{}_{}_{}.png", picture_stem, fps, i - frames + 7),
          image);
    }
    if (i % stride == step_frame) {
      pictures.push_back(image);
    } else if (i % stride == 0) {
      mixed_pictures.push_back(image);
    }
    previous = std::move(image);
  }
  run.frame_motion /= moving;
  run.repeated /= moving;
  run.flashes = meter.flashes_per_second();
  for (const double cost : costs) {
    run.cost_ms += cost / static_cast<double>(costs.size());
  }
  std::ranges::sort(costs);
  run.worst_ms = costs[costs.size() * 95 / 100];

  run.metrics = measure_pictures(pictures);
  run.mixed = fps > kReferenceFps ? measure_pictures(mixed_pictures) : run.metrics;
  return run;
}

// |ln(value / reference)|: 0.15 is 16% more or 14% less. The floors keep near-black, still pictures
// from turning rounding into large ratios.
double difference(const Run& run, const Run& reference, std::size_t metric) {
  constexpr std::array<double, kMetricCount> kFloors{0.01, 0.002, 0.02, 0.002};
  return std::abs(std::log((run.metrics[metric] + kFloors[metric]) /
                           (reference.metrics[metric] + kFloors[metric])));
}

std::string run_json(const Run& run) {
  std::string json = "{";
  std::string mixed;
  for (std::size_t m = 0; m < kMetricCount; ++m) {
    json += std::format("\"{}\": {:.5f}, ", kMetricNames[m], run.metrics[m]);
    mixed += std::format("{}\"{}\": {:.5f}", m == 0 ? "" : ", ", kMetricNames[m], run.mixed[m]);
  }
  json += std::format("\"mixed\": {{{}}}, ", mixed);
  return json + std::format("\"frame_motion\": {:.6f}, \"repeated\": {:.4f}, \"cost_ms\": {:.3f}, "
                            "\"p95_ms\": {:.3f}, \"flashes\": {}}}",
                            run.frame_motion, run.repeated, run.cost_ms, run.worst_ms, run.flashes);
}

std::string measure(const Options& opts, const fs::path& preset,
                    const spectrae::core::WavData& music) {
  const std::string stem = opts.pictures_dir.empty() ? "" : preset.stem().string();
  const Run reference = render(opts, preset, music, kReferenceFps, 0.0, 0, stem);
  std::array<double, kMetricCount> noise{};
  int noise_flashes = reference.flashes;
  unsigned int seed_offset = 0;
  for (const double offset : kNoiseOffsets) {
    const Run shifted =
        render(opts, preset, music, kReferenceFps, offset / kReferenceFps, ++seed_offset, "");
    noise_flashes = std::max(noise_flashes, shifted.flashes);
    for (std::size_t m = 0; m < kMetricCount; ++m) {
      noise[m] = std::max(noise[m], difference(shifted, reference, m));
    }
  }
  std::string json = std::format("{{\"id\": \"{}\", \"60\": {}, \"noise\": {{",
                                 preset.stem().string(), run_json(reference));
  for (std::size_t m = 0; m < kMetricCount; ++m) {
    json += std::format("{}\"{}\": {:.4f}", m == 0 ? "" : ", ", kMetricNames[m], noise[m]);
  }
  json += std::format(", \"flashes\": {}}}", noise_flashes);
  std::string line = preset.stem().string() + ":";
  for (const int fps : opts.rates) {
    const Run run = render(opts, preset, music, fps, 0.0, 0, stem);
    std::string off;
    for (std::size_t m = 0; m < kMetricCount; ++m) {
      if (const double d = difference(run, reference, m);
          d > std::max(kTolerance, 2.0 * noise[m])) {
        off += std::format("{}\"{}\"", off.empty() ? "" : ", ", kMetricNames[m]);
        line += std::format(" {} {} x{:.2f}", fps, kMetricNames[m],
                            run.metrics[m] / reference.metrics[m]);
      }
    }
    json += std::format(", \"{}\": {}, \"{}_differs\": [{}]", fps, run_json(run), fps, off);
  }
  std::cout << line << std::endl;
  return json + "}";
}

Options parse(int argc, char** argv) {
  Options opts;
  for (int i = 1; i + 1 < argc; i += 2) {
    const std::string_view flag = argv[i];
    const std::string value = argv[i + 1];
    if (flag == "--presets-dir") {
      opts.presets_dir = value;
    } else if (flag == "--textures-dir") {
      opts.textures_dir = value;
    } else if (flag == "--out") {
      opts.out = value;
    } else if (flag == "--pictures-dir") {
      opts.pictures_dir = value;
    } else if (flag == "--filter") {
      opts.filter = value;
    } else if (flag == "--seconds") {
      opts.seconds = std::max(std::stoi(value), 4);
    } else if (flag == "--shard") { // I/N
      opts.shard = std::stoul(value);
      opts.shards = std::max(std::stoul(value.substr(value.find('/') + 1)), 1UL);
    } else if (flag == "--rates") {
      opts.rates.clear();
      for (std::size_t at = 0; at < value.size();) {
        const std::size_t end = std::min(value.find(',', at), value.size());
        const int fps = std::stoi(value.substr(at, end - at));
        if (fps <= 0 || fps % kPicturesPerSecond != 0) {
          throw std::runtime_error(
              std::format("rates must be multiples of {}", kPicturesPerSecond));
        }
        opts.rates.push_back(fps);
        at = end + 1;
      }
    } else {
      throw std::runtime_error("unknown option " + std::string(flag));
    }
  }
  if (argc % 2 == 0 || opts.presets_dir.empty() || opts.out.empty()) {
    throw std::runtime_error(
        "usage: spectrae_framerate --presets-dir DIR --out FILE.json [--textures-dir DIR]\n"
        "         [--rates 30,120,180] [--seconds 6] [--filter TEXT] [--shard I/N]\n"
        "         [--pictures-dir DIR]");
  }
  return opts;
}

} // namespace

int main(int argc, char** argv) {
  try {
    const Options opts = parse(argc, argv);
    std::vector<fs::path> presets;
    for (const fs::directory_entry& entry : fs::directory_iterator(opts.presets_dir)) {
      if (entry.path().extension() == ".milk" &&
          entry.path().filename().string().find(opts.filter) != std::string::npos) {
        presets.push_back(entry.path());
      }
    }
    std::ranges::sort(presets);
    const spectrae::core::WavData music =
        triage::generate_thumbnail_music({kSampleRate, kChannels, opts.seconds + 0.1});
    if (!opts.pictures_dir.empty()) {
      fs::create_directories(opts.pictures_dir);
    }

    // Rasterizes in this thread, so its CPU time is the whole cost. Must precede the context.
    setenv("LP_NUM_THREADS", "0", 1);
    HeadlessEglContext ctx;
    std::string json;
    for (std::size_t i = opts.shard; i < presets.size(); i += opts.shards) {
      json += (json.empty() ? "" : ",\n") + measure(opts, presets[i], music);
    }
    std::ofstream out(opts.out);
    out << "[\n" << json << "\n]\n";
    out.close();
    if (!out) {
      throw std::runtime_error("failed to write " + opts.out.string());
    }
    return 0;
  } catch (const std::exception& ex) {
    std::cerr << "spectrae_framerate error: " << ex.what() << '\n';
    return 1;
  }
}
