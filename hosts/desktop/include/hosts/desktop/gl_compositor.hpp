#pragma once

#include "ui/software_raster.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>

namespace spectrae::hosts::desktop {

// Presents a frame: upscales the engine's internal render to the output framebuffer, then
// alpha-blends the overlay texture on top. Needs a current GLES 3.0 or OpenGL 3.3 Core context
// for its lifetime. Throws std::runtime_error if a shader fails to build or a GL call fails.
class GlCompositor {
public:
  GlCompositor();
  ~GlCompositor();
  GlCompositor(const GlCompositor&) = delete;
  GlCompositor& operator=(const GlCompositor&) = delete;

  // Scales the bottom-left `src_w` x `src_h` of `src_fbo` to fill `dst_fbo` (`dst_w` x `dst_h`).
  void blit(std::uint32_t src_fbo, std::uint32_t src_w, std::uint32_t src_h, std::uint32_t dst_fbo,
            std::uint32_t dst_w, std::uint32_t dst_h);

  // Blends a top-row-first premultiplied-alpha RGBA overlay over `dst_fbo`. Re-uploads it only
  // when `changed` (or its size differs from the last upload).
  void draw_overlay(const ui::RgbaImage& overlay, bool changed, std::uint32_t dst_fbo,
                    std::uint32_t dst_w, std::uint32_t dst_h);

  // Waits for the GPU (glFinish). Stalls the pipeline: only for headless runs that read pixels
  // back, never in a presenting frame loop (use GpuFrameTimer to measure GPU time there).
  static void finish();

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// Measures the GPU time of whole frames with timer queries (core in OpenGL 3.3, on GLES 3.0 from
// GL_EXT_disjoint_timer_query) without ever waiting for the GPU: a few queries stay in flight and
// each result is read only once the driver reports it available, frames later. A frame that finds
// every query in flight goes unmeasured. Without timer queries it does nothing and poll() always
// returns nullopt. Needs a current GLES 3.0 or OpenGL 3.3 Core context.
class GpuFrameTimer {
public:
  static constexpr std::size_t kQueriesInFlight = 4;

  GpuFrameTimer();
  ~GpuFrameTimer();
  GpuFrameTimer(const GpuFrameTimer&) = delete;
  GpuFrameTimer& operator=(const GpuFrameTimer&) = delete;

  [[nodiscard]] bool supported() const;
  // Brackets the GL commands of one frame (begin before the first, end before the swap).
  void begin();
  void end();
  // GPU milliseconds of the newest frame whose result arrived since the last call, if any. Results
  // that straddle a GPU disjoint event (for example a clock change) are dropped.
  [[nodiscard]] std::optional<double> poll();
  // Ignores the results of every query issued so far (and the open one), still draining them, so
  // frames measured before a render scale change, engine switch, or resume never reach the
  // governor. Queries begun afterwards count as usual.
  void discard_in_flight();

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace spectrae::hosts::desktop
