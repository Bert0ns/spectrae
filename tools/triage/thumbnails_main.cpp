// spectrae_thumbnails: renders one JPEG per .milk preset of a pack directory headlessly through
// ProjectMEngine. tools/pack/build_pack.py runs it; see docs/design.md.
//
// Frame time comes from ports::FixedClock and audio from ports::MemoryAudioSource, so the same pack
// gives the same bytes on every run.

#include "adapters/engine_native/native_shader_engine.hpp"
#include "adapters/engine_projectm/projectm_engine.hpp"
#include "adapters/render_gl/headless_egl.hpp"
#include "adapters/render_gl/image_buffer.hpp"
#include "adapters/render_gl/offscreen_framebuffer.hpp"
#include "core/wav.hpp"
#include "ports/i_audio_source.hpp"
#include "ports/i_clock.hpp"
#include "tools/triage/thumbnail.hpp"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#define STBI_WRITE_NO_STDIO
#include <stb_image_write.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;
namespace triage = spectrae::tools::triage;
using spectrae::adapters::engine_native::NativeShaderEngine;
using spectrae::adapters::engine_projectm::ProjectMConfig;
using spectrae::adapters::engine_projectm::ProjectMEngine;
using spectrae::adapters::render_gl::HeadlessEglContext;
using spectrae::adapters::render_gl::ImageBuffer;
using spectrae::adapters::render_gl::OffscreenFramebuffer;

constexpr std::uint32_t kWidth = 400;
constexpr std::uint32_t kHeight = 225;
constexpr std::uint32_t kFrames = 600; // 10 seconds at 60 FPS.
constexpr std::uint32_t kSampleEvery = 30;
constexpr std::size_t kMaxBytes = 24 * 1024;
constexpr std::uint32_t kSampleRate = 48000;
constexpr std::uint32_t kChannels = 2;
constexpr std::size_t kSamplesPerFrame = (kSampleRate / 60) * kChannels;

struct Thumbnail {
  ImageBuffer image;
  triage::FrameStats stats;
  std::uint32_t frame = 0;
};

// Pass a fresh engine, so no state leaks between presets.
Thumbnail render_best_frame(spectrae::ports::IVisualizerEngine& engine, const std::string& preset,
                            const spectrae::core::WavData& music) {
  OffscreenFramebuffer fbo(kWidth, kHeight);
  if (!engine.load_preset({preset, preset}, {})) {
    throw std::runtime_error("cannot load " + preset);
  }
  spectrae::ports::MemoryAudioSource audio(music, "thumbnail_music");
  spectrae::ports::FixedClock clock;
  std::array<float, kSamplesPerFrame> pcm{};
  Thumbnail best;
  double best_score = -1.0;
  for (std::uint32_t frame = 1; frame <= kFrames; ++frame) {
    pcm.fill(0.0F);
    (void)audio.read(pcm);
    engine.submit_audio({pcm, kSampleRate, kChannels});
    engine.render_frame(clock.tick(), fbo.target());
    if (frame % kSampleEvery != 0) {
      continue;
    }
    ImageBuffer image = fbo.read_pixels();
    const triage::FrameStats stats = triage::frame_stats(image.rgba);
    if (const double score = triage::thumbnail_score(stats); score > best_score) {
      best_score = score;
      best = {std::move(image), stats, frame};
    }
  }
  return best;
}

// The best quality that fits kMaxBytes.
std::string encode_jpeg(const ImageBuffer& image) {
  for (int quality = 75; quality >= 30; quality -= 5) {
    std::string bytes;
    const auto append = [](void* context, void* data, int size) {
      static_cast<std::string*>(context)->append(static_cast<const char*>(data),
                                                 static_cast<std::size_t>(size));
    };
    if (stbi_write_jpg_to_func(append, &bytes, static_cast<int>(image.width),
                               static_cast<int>(image.height), 4, image.rgba.data(),
                               quality) == 0) {
      throw std::runtime_error("JPEG encoding failed");
    }
    if (bytes.size() <= kMaxBytes) {
      return bytes;
    }
  }
  throw std::runtime_error(std::format("JPEG does not fit {} bytes", kMaxBytes));
}

void write_thumbnail(const Thumbnail& best, const fs::path& out_dir, const std::string& stem) {
  const std::string jpeg = encode_jpeg(best.image);
  std::ofstream out(out_dir / (stem + ".jpg"), std::ios::binary);
  out << jpeg;
  out.close();
  if (!out) {
    throw std::runtime_error("failed to write the thumbnail of " + stem);
  }
  const std::string_view warning = triage::thumbnail_warning(best.stats);
  std::cout << std::format("{}{}: frame {}, luminance {:.3f}, contrast {:.3f}, {} bytes\n",
                           warning.empty() ? "" : std::format("warning: {}: ", warning), stem,
                           best.frame, best.stats.mean_luminance, best.stats.contrast, jpeg.size());
}

} // namespace

int main(int argc, char** argv) {
  try {
    if (argc != 3) {
      std::cerr << "Usage: spectrae_thumbnails PACK_DIR OUT_DIR\n"
                   "Renders PACK_DIR/presets/*.milk with PACK_DIR/textures to OUT_DIR/*.jpg,\n"
                   "and the built-in Spectrum bars to OUT_DIR/spectrum_bars.jpg\n";
      return 2;
    }
    const fs::path pack_dir = argv[1];
    const fs::path out_dir = argv[2];
    std::vector<fs::path> presets;
    for (const fs::directory_entry& entry : fs::directory_iterator(pack_dir / "presets")) {
      if (entry.path().extension() == ".milk") {
        presets.push_back(entry.path());
      }
    }
    std::sort(presets.begin(), presets.end());
    fs::create_directories(out_dir);
    const spectrae::core::WavData music =
        triage::generate_thumbnail_music({kSampleRate, kChannels, kFrames / 60.0});

    // Must precede context creation; see tools/triage/main.cpp.
    setenv("LP_NUM_THREADS", "0", 0);
    HeadlessEglContext ctx;
    ProjectMConfig config;
    if (const fs::path textures = pack_dir / "textures"; fs::is_directory(textures)) {
      config.texture_search_paths.push_back(textures.string());
    }
    for (const fs::path& preset : presets) {
      ProjectMEngine engine(config);
      write_thumbnail(render_best_frame(engine, preset.string(), music), out_dir,
                      preset.stem().string());
    }
    NativeShaderEngine native;
    write_thumbnail(
        render_best_frame(native, std::string(NativeShaderEngine::kSpectrumBars), music), out_dir,
        "spectrum_bars");
    return 0;
  } catch (const std::exception& ex) {
    std::cerr << "spectrae_thumbnails error: " << ex.what() << '\n';
    return 1;
  }
}
