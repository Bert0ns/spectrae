#pragma once

#include "core/preset_catalog.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>

namespace spectrae::hosts::desktop {

struct CapturedThumbnail {
  std::string preset_id;
  std::string thumbnail_rel_path; // Relative to imported_dir, e.g. "thumbnails/<stem>.jpg".
};

// Captures a 400x225 JPEG thumbnail for an imported preset a few seconds into its first play,
// using an asynchronous GL Pixel Buffer Object (PBO) readback collected several frames later so
// the render thread never stalls the GPU. JPEG encoding and atomic file writes run on a background
// thread. Needs a current GLES 3.0 or OpenGL 3.3 Core context during tick() and destruction.
class ThumbnailCapturer {
public:
  static constexpr std::uint32_t kWidth = 400;
  static constexpr std::uint32_t kHeight = 225;
  static constexpr double kCaptureDelaySeconds = 3.0;
  static constexpr std::uint32_t kReadbackDelayFrames = 3;

  explicit ThumbnailCapturer(std::filesystem::path imported_dir);
  ~ThumbnailCapturer();
  ThumbnailCapturer(const ThumbnailCapturer&) = delete;
  ThumbnailCapturer& operator=(const ThumbnailCapturer&) = delete;

  // Call once per rendered frame (after rendering the visual into `src_fbo`, before overlay).
  // Returns a CapturedThumbnail once its JPEG has been written to disk.
  [[nodiscard]] std::optional<CapturedThumbnail> tick(const core::PresetMetadata* current,
                                                      double dt_seconds, std::uint32_t src_fbo,
                                                      std::uint32_t src_w, std::uint32_t src_h);

  // Drops in-flight GL state (call after a GL context reset).
  void reset_gl();

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace spectrae::hosts::desktop
