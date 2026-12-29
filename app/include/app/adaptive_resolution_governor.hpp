#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace spectrae::app {

enum class MeshTier : std::uint8_t { Low, Medium, High };

struct Dimensions {
  std::uint32_t width = 0;
  std::uint32_t height = 0;
};

struct ResolutionDecision {
  float scale = 1.0F;
  MeshTier mesh_tier = MeshTier::High;
  std::uint32_t mesh_w = 48;
  std::uint32_t mesh_h = 36;
  float p95_ms = 0.0F;
};

struct GovernorConfig {
  float high_watermark_ms = 15.0F;
  float low_watermark_ms = 11.5F;
  float min_scale = 0.50F;
  float max_scale = 1.00F;
  std::uint32_t down_hold_frames = 15;
  std::uint32_t up_hold_frames = 90;
  std::uint32_t cooldown_frames = 30;
  // Scale to start at (and return to on reset()): the largest step at or below it, clamped to
  // [min_scale, max_scale]. Defaults to max_scale.
  float initial_scale = 1.00F;
};

// Output pixel count above which initial_scale_for_output() starts below full scale (1920x1080).
inline constexpr std::uint64_t kInitialScaleFullPixels = 1920ULL * 1080ULL;
// Internal pixel budget initial_scale_for_output() targets for larger outputs (1280x720).
inline constexpr std::uint64_t kInitialScalePixelBudget = 1280ULL * 720ULL;

// A starting render scale for an output, so very dense screens (foldables, 1440p phones) do not
// render their first frames at full resolution before the governor steps down: 1.0 up to
// 1920x1080 pixels, otherwise sqrt(kInitialScalePixelBudget / pixels). The governor rounds it down
// to a step and raises it again once frames have headroom.
[[nodiscard]] float initial_scale_for_output(std::uint32_t width, std::uint32_t height);

// Adjusts internal FBO render scale and mesh tier from a rolling p95 frame time window.
// Uses asymmetric hold windows and a post-change cooldown to prevent oscillation. Steps down one
// step at a time, and up straight to the highest step the measured load leaves room for.
class AdaptiveResolutionGovernor {
public:
  static constexpr std::size_t kWindowSize = 60;
  static constexpr std::array<float, 5> kScaleSteps{0.50F, 0.625F, 0.75F, 0.875F, 1.00F};

  explicit AdaptiveResolutionGovernor(GovernorConfig config = {});

  ResolutionDecision observe(float frame_ms);
  // Hold the resolution and mesh during a crossfade while still measuring catch-up headroom.
  // Returns true when changing modes discards the old cost history.
  bool set_scale_held(bool held);
  // The frame limit in use, 0 for none. A limit below 60 fps leaves more time per frame, and GPUs
  // lower their clocks to use it, so the same frame costs more: only a cost that no longer fits
  // that time lowers the scale. The scale still rises only as far as 60 fps would allow, since a
  // limit is there to save power.
  void set_frame_limit_fps(int fps);
  void reset();

  [[nodiscard]] ResolutionDecision current() const;
  // Whether a frame may run two animation steps to keep its speed below 60 fps, see
  // ports::IVisualizerEngine::set_catch_up(). Frames that are slow because of what they cost would
  // only get slower. Without a limit below 60 fps, that is any cost above the high watermark. With
  // one, the frames are meant to be slow, so a lower scale has to fail to make them fit first.
  [[nodiscard]] bool catch_up() const {
    return catch_up_;
  }
  [[nodiscard]] Dimensions compute_internal_dimensions(std::uint32_t output_w,
                                                       std::uint32_t output_h) const;

private:
  [[nodiscard]] float compute_p95() const;

  GovernorConfig config_;
  float step_down_ms_ = 0.0F; // high_watermark_ms, or more with a low frame limit.
  std::size_t min_step_index_ = 0;
  std::size_t max_step_index_ = kScaleSteps.size() - 1;
  std::size_t initial_step_index_ = kScaleSteps.size() - 1;
  std::size_t step_index_ = kScaleSteps.size() - 1;

  std::array<float, kWindowSize> window_{};
  std::size_t count_ = 0;
  std::size_t write_index_ = 0;
  float p95_ms_ = 0.0F;

  std::uint32_t over_frames_ = 0;
  std::uint32_t under_frames_ = 0;
  std::uint32_t cooldown_remaining_ = 0;
  bool scale_held_ = false;
  bool catch_up_ = true;
};

} // namespace spectrae::app
