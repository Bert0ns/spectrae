#include "hosts/desktop/thumbnail_capturer.hpp"

#include "spectrae_gl/gl.hpp"

#include <algorithm>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <set>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

namespace spectrae::hosts::desktop {
namespace {

namespace fs = std::filesystem;

constexpr int kJpegQuality = 82;

struct EncodeJob {
  std::string preset_id;
  std::string rel_path;
  fs::path dest_path;
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::vector<std::uint8_t> rgb;
};

void stbi_append_vec(void* context, void* data, int size) {
  if (size <= 0) {
    return;
  }
  auto* out = static_cast<std::vector<std::uint8_t>*>(context);
  const auto* bytes = static_cast<const std::uint8_t*>(data);
  out->insert(out->end(), bytes, bytes + size);
}

bool write_jpeg_atomic(const fs::path& dest, std::uint32_t width, std::uint32_t height,
                       const std::vector<std::uint8_t>& rgb) {
  std::vector<std::uint8_t> jpeg;
  jpeg.reserve(32768);
  if (stbi_write_jpg_to_func(&stbi_append_vec, &jpeg, static_cast<int>(width),
                             static_cast<int>(height), 3, rgb.data(), kJpegQuality) == 0 ||
      jpeg.empty()) {
    return false;
  }
  std::error_code ec;
  if (dest.has_parent_path()) {
    fs::create_directories(dest.parent_path(), ec);
    if (ec) {
      return false;
    }
  }
  fs::path tmp = dest;
  tmp += ".tmp";
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out) {
      return false;
    }
    out.write(reinterpret_cast<const char*>(jpeg.data()),
              static_cast<std::streamsize>(jpeg.size()));
    out.flush();
    out.close();
    if (!out) {
      fs::remove(tmp, ec);
      return false;
    }
  }
  fs::rename(tmp, dest, ec);
  if (ec) {
    fs::remove(tmp, ec);
    return false;
  }
  return true;
}

std::string thumbnail_stem_for_preset(const core::PresetMetadata& preset) {
  const fs::path p(preset.path);
  std::string stem = p.stem().string();
  if (stem.empty()) {
    stem = "thumb";
  }
  return stem;
}

} // namespace

struct ThumbnailCapturer::Impl {
  fs::path imported_dir;

  // GL objects (lazily created on first capture, destroyed with context current).
  GLuint fbo = 0;
  GLuint color_tex = 0;
  GLuint pbo = 0;
  bool gl_ready = false;

  // Tracking state on the render thread.
  std::string tracking_id;
  double elapsed = 0.0;
  std::set<std::string, std::less<>> attempted;

  // In-flight PBO readback state.
  bool pbo_in_flight = false;
  std::uint32_t pbo_frames_waited = 0;
  std::string pbo_preset_id;
  std::string pbo_stem;

  // Background JPEG encoder thread.
  std::mutex mutex;
  std::condition_variable wake;
  std::optional<EncodeJob> pending_job;
  std::optional<CapturedThumbnail> finished;
  bool stop = false;
  std::thread worker;

  explicit Impl(fs::path dir) : imported_dir(std::move(dir)), worker([this] { run_worker(); }) {}

  ~Impl() {
    {
      const std::lock_guard lock(mutex);
      stop = true;
    }
    wake.notify_one();
    worker.join();
    destroy_gl();
  }

  void run_worker() {
    std::unique_lock lock(mutex);
    while (true) {
      wake.wait(lock, [this] { return stop || pending_job.has_value(); });
      if (stop) {
        return;
      }
      EncodeJob job = std::move(*pending_job);
      pending_job.reset();
      lock.unlock();

      const bool ok = write_jpeg_atomic(job.dest_path, job.width, job.height, job.rgb);

      lock.lock();
      if (ok) {
        finished = CapturedThumbnail{std::move(job.preset_id), std::move(job.rel_path)};
      }
    }
  }

  bool ensure_gl() {
    if (gl_ready) {
      return true;
    }
    while (glGetError() != GL_NO_ERROR) {
    }
    glGenTextures(1, &color_tex);
    glBindTexture(GL_TEXTURE_2D, color_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, static_cast<GLsizei>(kWidth),
                 static_cast<GLsizei>(kHeight), 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glBindTexture(GL_TEXTURE_2D, 0);

    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color_tex, 0);
    const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    glGenBuffers(1, &pbo);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, pbo);
    glBufferData(GL_PIXEL_PACK_BUFFER, static_cast<GLsizeiptr>(std::size_t{kWidth} * kHeight * 4U),
                 nullptr, GL_STREAM_READ);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);

    if (status != GL_FRAMEBUFFER_COMPLETE || glGetError() != GL_NO_ERROR) {
      destroy_gl();
      return false;
    }
    gl_ready = true;
    return true;
  }

  void destroy_gl() {
    if (pbo != 0U) {
      glDeleteBuffers(1, &pbo);
      pbo = 0;
    }
    if (fbo != 0U) {
      glDeleteFramebuffers(1, &fbo);
      fbo = 0;
    }
    if (color_tex != 0U) {
      glDeleteTextures(1, &color_tex);
      color_tex = 0;
    }
    gl_ready = false;
    pbo_in_flight = false;
    pbo_frames_waited = 0;
  }

  void start_pbo_readback(std::uint32_t src_fbo, std::uint32_t src_w, std::uint32_t src_h,
                          const core::PresetMetadata& preset) {
    if (src_w == 0U || src_h == 0U || !ensure_gl()) {
      return;
    }
    while (glGetError() != GL_NO_ERROR) {
    }
    GLint prev_read_fbo = 0;
    GLint prev_draw_fbo = 0;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &prev_read_fbo);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &prev_draw_fbo);

    glBindFramebuffer(GL_READ_FRAMEBUFFER, src_fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo);
    glBlitFramebuffer(0, 0, static_cast<GLint>(src_w), static_cast<GLint>(src_h), 0, 0,
                      static_cast<GLint>(kWidth), static_cast<GLint>(kHeight), GL_COLOR_BUFFER_BIT,
                      GL_LINEAR);
    if (glGetError() != GL_NO_ERROR) {
      glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(prev_read_fbo));
      glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(prev_draw_fbo));
      return;
    }

    glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, pbo);
    // Asynchronous DMA into the PBO: returns immediately without stalling the GPU.
    glReadPixels(0, 0, static_cast<GLsizei>(kWidth), static_cast<GLsizei>(kHeight), GL_RGBA,
                 GL_UNSIGNED_BYTE, nullptr);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);

    glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(prev_read_fbo));
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(prev_draw_fbo));

    if (glGetError() != GL_NO_ERROR) {
      return;
    }

    pbo_in_flight = true;
    pbo_frames_waited = 0;
    pbo_preset_id = preset.id;
    pbo_stem = thumbnail_stem_for_preset(preset);
    attempted.insert(preset.id);
  }

  void collect_pbo() {
    if (!gl_ready || pbo == 0U) {
      pbo_in_flight = false;
      return;
    }
    const std::size_t rgba_bytes = std::size_t{kWidth} * kHeight * 4U;
    glBindBuffer(GL_PIXEL_PACK_BUFFER, pbo);
    const auto* mapped = static_cast<const std::uint8_t*>(glMapBufferRange(
        GL_PIXEL_PACK_BUFFER, 0, static_cast<GLsizeiptr>(rgba_bytes), GL_MAP_READ_BIT));
    std::vector<std::uint8_t> rgb;
    if (mapped != nullptr) {
      rgb.resize(std::size_t{kWidth} * kHeight * 3U);
      // Flip vertically (GL origin is bottom-left; JPEG is top-left) and strip alpha.
      for (std::uint32_t y = 0; y < kHeight; ++y) {
        const std::uint8_t* src_row = mapped + std::size_t{kHeight - 1U - y} * kWidth * 4U;
        std::uint8_t* dst_row = rgb.data() + std::size_t{y} * kWidth * 3U;
        for (std::uint32_t x = 0; x < kWidth; ++x) {
          dst_row[x * 3U] = src_row[x * 4U];
          dst_row[x * 3U + 1U] = src_row[x * 4U + 1U];
          dst_row[x * 3U + 2U] = src_row[x * 4U + 2U];
        }
      }
      glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
    }
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    pbo_in_flight = false;

    if (!rgb.empty()) {
      const std::string rel = "thumbnails/" + pbo_stem + ".jpg";
      EncodeJob job{
          .preset_id = pbo_preset_id,
          .rel_path = rel,
          .dest_path = imported_dir / fs::path(rel),
          .width = kWidth,
          .height = kHeight,
          .rgb = std::move(rgb),
      };
      {
        const std::lock_guard lock(mutex);
        pending_job = std::move(job);
      }
      wake.notify_one();
    }
  }
};

ThumbnailCapturer::ThumbnailCapturer(std::filesystem::path imported_dir)
    : impl_(std::make_unique<Impl>(std::move(imported_dir))) {}

ThumbnailCapturer::~ThumbnailCapturer() = default;

std::optional<CapturedThumbnail> ThumbnailCapturer::tick(const core::PresetMetadata* current,
                                                         double dt_seconds, std::uint32_t src_fbo,
                                                         std::uint32_t src_w, std::uint32_t src_h) {
  Impl& s = *impl_;

  // Return any completed background thumbnail write first.
  std::optional<CapturedThumbnail> done;
  {
    const std::lock_guard lock(s.mutex);
    if (s.finished.has_value()) {
      done = std::move(s.finished);
      s.finished.reset();
    }
  }
  if (done) {
    return done;
  }

  // Advance any in-flight PBO readback; collect after kReadbackDelayFrames.
  if (s.pbo_in_flight) {
    if (++s.pbo_frames_waited >= kReadbackDelayFrames) {
      s.collect_pbo();
    }
    return std::nullopt;
  }

  if (s.imported_dir.empty() || current == nullptr || !current->imported ||
      !current->thumbnail.empty() || s.attempted.contains(current->id)) {
    s.tracking_id.clear();
    s.elapsed = 0.0;
    return std::nullopt;
  }

  // Avoid starting another readback while the worker is still encoding the previous one.
  {
    const std::lock_guard lock(s.mutex);
    if (s.pending_job.has_value()) {
      return std::nullopt;
    }
  }

  if (s.tracking_id != current->id) {
    s.tracking_id = current->id;
    s.elapsed = 0.0;
    return std::nullopt;
  }

  if (dt_seconds > 0.0) {
    s.elapsed += dt_seconds;
  }
  if (s.elapsed >= kCaptureDelaySeconds) {
    s.start_pbo_readback(src_fbo, src_w, src_h, *current);
  }
  return std::nullopt;
}

void ThumbnailCapturer::reset_gl() {
  impl_->destroy_gl();
}

} // namespace spectrae::hosts::desktop
