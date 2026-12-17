#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>

namespace spectrae::hosts::desktop {

// Presents the engine's internal render; GlOverlayRenderer then draws on top. Needs a current GLES
// 3.0 or OpenGL 3.3 Core context and holds no GL object.
class GlCompositor {
public:
  // Scales the bottom-left `src_w` x `src_h` of `src_fbo` to fill `dst_fbo` (`dst_w` x `dst_h`).
  // Throws std::runtime_error if a GL call fails.
  static void blit(std::uint32_t src_fbo, std::uint32_t src_w, std::uint32_t src_h,
                   std::uint32_t dst_fbo, std::uint32_t dst_w, std::uint32_t dst_h);

  // Waits for the GPU (glFinish). Stalls the pipeline: only for headless runs that read pixels
  // back, never in a presenting frame loop (use GpuFrameTimer to measure GPU time there).
  static void finish();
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
