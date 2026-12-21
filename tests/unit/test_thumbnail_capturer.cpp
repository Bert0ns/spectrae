#include "adapters/render_gl/headless_egl.hpp"
#include "adapters/render_gl/offscreen_framebuffer.hpp"
#include "core/preset_catalog.hpp"
#include "hosts/desktop/background_images.hpp"
#include "hosts/desktop/thumbnail_capturer.hpp"
#include "spectrae_gl/gl.hpp"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <thread>
#include <vector>

namespace {

namespace fs = std::filesystem;

struct TempDir {
  fs::path path;
  TempDir() {
    static std::atomic<std::uint64_t> counter{0};
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    path = fs::temp_directory_path() /
           ("spectrae_thumb_pbo_" + std::to_string(stamp) + "_" + std::to_string(++counter));
    fs::create_directories(path);
  }
  ~TempDir() {
    std::error_code ec;
    fs::remove_all(path, ec);
  }
};

} // namespace

TEST_CASE("ThumbnailCapturer captures 400x225 JPEG via non-blocking PBO frames later",
          "[render][pbo]") {
  TempDir tmp;
  spectrae::adapters::render_gl::HeadlessEglContext ctx;
  spectrae::adapters::render_gl::OffscreenFramebuffer fbo(640, 360);

  // Fill the source FBO with a non-black color.
  glBindFramebuffer(GL_FRAMEBUFFER, fbo.target().framebuffer);
  glViewport(0, 0, 640, 360);
  glClearColor(0.85F, 0.35F, 0.15F, 1.0F);
  glClear(GL_COLOR_BUFFER_BIT);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);

  spectrae::core::PresetMetadata imported;
  imported.id = "imported/test_visual_12345678";
  imported.name = "Test Visual";
  imported.path = (tmp.path / "presets" / "test_visual_12345678.milk").string();
  imported.imported = true;

  spectrae::hosts::desktop::ThumbnailCapturer capturer(tmp.path);

  // First 2.5 s: no capture yet.
  CHECK(!capturer.tick(&imported, 0.0, fbo.target().framebuffer, 640, 360).has_value());
  CHECK(!capturer.tick(&imported, 2.5, fbo.target().framebuffer, 640, 360).has_value());

  // Cross 3.0 s: triggers PBO readback, collected kReadbackDelayFrames later.
  std::optional<spectrae::hosts::desktop::CapturedThumbnail> captured;
  for (int i = 0; i < 40 && !captured.has_value(); ++i) {
    captured = capturer.tick(&imported, 0.6, fbo.target().framebuffer, 640, 360);
    if (!captured.has_value()) {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
  }
  REQUIRE(captured.has_value());
  CHECK(captured->preset_id == imported.id);
  CHECK(captured->thumbnail_rel_path == "thumbnails/test_visual_12345678.jpg");

  const fs::path jpg_path = tmp.path / captured->thumbnail_rel_path;
  REQUIRE(fs::is_regular_file(jpg_path));
  std::ifstream in(jpg_path, std::ios::binary);
  const std::vector<char> bytes((std::istreambuf_iterator<char>(in)),
                                std::istreambuf_iterator<char>());
  const auto decoded = spectrae::hosts::desktop::decode_image(
      {reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size()});
  REQUIRE(decoded.has_value());
  CHECK(decoded->width == spectrae::hosts::desktop::ThumbnailCapturer::kWidth);
  CHECK(decoded->height == spectrae::hosts::desktop::ThumbnailCapturer::kHeight);
  // Center pixel should be close to our warm orange clear color.
  const std::size_t center =
      (std::size_t{decoded->height / 2} * decoded->width + decoded->width / 2) * 4U;
  CHECK(decoded->rgba[center] > 180U);
  CHECK(decoded->rgba[center + 2] < 80U);
}
