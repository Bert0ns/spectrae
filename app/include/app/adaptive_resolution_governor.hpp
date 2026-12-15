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
  float target_frame_ms = 16.67F;
  float high_watermark_ms = 15.0F;
  float low_watermark_ms = 11.5F;
  float min_scale = 0.50F;
  float max_scale = 1.00F;
  std::uint32_t down_hold_frames = 15;
  std::uint32_t up_hold_frames = 90;
  std::uint32_t cooldown_frames = 30;
};

// Adjusts internal FBO render scale and mesh tier from a rolling p95 frame time window.
// Uses asymmetric hold windows and a post-change cooldown to prevent oscillation.
class AdaptiveResolutionGovernor {
public:
  static constexpr std::size_t kWindowSize = 60;
  static constexpr std::array<float, 5> kScaleSteps{0.50F, 0.625F, 0.75F, 0.875F, 1.00F};

  explicit AdaptiveResolutionGovernor(GovernorConfig config = {});

  ResolutionDecision observe(float frame_ms);
  void reset();

  [[nodiscard]] ResolutionDecision current() const;
  [[nodiscard]] Dimensions compute_internal_dimensions(std::uint32_t output_w,
                                                       std::uint32_t output_h) const;

private:
  [[nodiscard]] float compute_p95() const;

  GovernorConfig config_;
  std::size_t min_step_index_ = 0;
  std::size_t max_step_index_ = kScaleSteps.size() - 1;
  std::size_t step_index_ = kScaleSteps.size() - 1;

  std::array<float, kWindowSize> window_{};
  std::size_t count_ = 0;
  std::size_t write_index_ = 0;
  float p95_ms_ = 0.0F;

  std::uint32_t over_frames_ = 0;
  std::uint32_t under_frames_ = 0;
  std::uint32_t cooldown_remaining_ = 0;
};

} // namespace spectrae::app
