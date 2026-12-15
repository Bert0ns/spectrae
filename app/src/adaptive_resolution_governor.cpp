#include "app/adaptive_resolution_governor.hpp"

#include <algorithm>
#include <cmath>

namespace spectrae::app {
namespace {

constexpr std::uint32_t kMinInternalDimension = 64U;

struct MeshDimensions {
  MeshTier tier;
  std::uint32_t width;
  std::uint32_t height;
};

MeshDimensions mesh_for_scale(float scale) {
  if (scale <= 0.625F) {
    return {MeshTier::Low, 24U, 18U};
  }
  if (scale <= 0.875F) {
    return {MeshTier::Medium, 36U, 27U};
  }
  return {MeshTier::High, 48U, 36U};
}

std::uint32_t scale_even_dimension(std::uint32_t output_dim, float scale) {
  const double scaled = static_cast<double>(output_dim) * static_cast<double>(scale);
  const auto rounded = static_cast<std::uint32_t>(std::max(0.0, std::floor(scaled + 0.5)));
  const std::uint32_t even = (rounded + 1U) & ~1U;
  return std::max(kMinInternalDimension, even);
}

} // namespace

AdaptiveResolutionGovernor::AdaptiveResolutionGovernor(GovernorConfig config) : config_(config) {
  const float min_scale = std::clamp(config_.min_scale, kScaleSteps.front(), kScaleSteps.back());
  const float max_scale = std::clamp(config_.max_scale, min_scale, kScaleSteps.back());
  config_.min_scale = min_scale;
  config_.max_scale = max_scale;

  min_step_index_ = 0;
  while (min_step_index_ + 1 < kScaleSteps.size() && kScaleSteps[min_step_index_] < min_scale) {
    ++min_step_index_;
  }
  max_step_index_ = kScaleSteps.size() - 1;
  while (max_step_index_ > min_step_index_ && kScaleSteps[max_step_index_] > max_scale) {
    --max_step_index_;
  }
  step_index_ = max_step_index_;
}

ResolutionDecision AdaptiveResolutionGovernor::observe(float frame_ms) {
  const float sanitized = (std::isfinite(frame_ms) && frame_ms >= 0.0F) ? frame_ms : 0.0F;
  window_[write_index_] = sanitized;
  write_index_ = (write_index_ + 1) % kWindowSize;
  if (count_ < kWindowSize) {
    ++count_;
  }
  p95_ms_ = compute_p95();

  if (cooldown_remaining_ > 0) {
    --cooldown_remaining_;
    over_frames_ = 0;
    under_frames_ = 0;
    return current();
  }

  const std::uint32_t down_hold = std::max<std::uint32_t>(config_.down_hold_frames, 1U);
  const std::uint32_t up_hold = std::max<std::uint32_t>(config_.up_hold_frames, 1U);

  if (p95_ms_ > config_.high_watermark_ms) {
    ++over_frames_;
    under_frames_ = 0;
    if (over_frames_ >= down_hold) {
      if (step_index_ > min_step_index_) {
        --step_index_;
        cooldown_remaining_ = config_.cooldown_frames;
        // Discard pre-change timings so stale frames from the heavier scale do not cascade.
        count_ = 0;
        write_index_ = 0;
      }
      over_frames_ = 0;
    }
  } else if (p95_ms_ < config_.low_watermark_ms) {
    ++under_frames_;
    over_frames_ = 0;
    if (under_frames_ >= up_hold) {
      if (step_index_ < max_step_index_) {
        ++step_index_;
        cooldown_remaining_ = config_.cooldown_frames;
        count_ = 0;
        write_index_ = 0;
      }
      under_frames_ = 0;
    }
  } else {
    over_frames_ = 0;
    under_frames_ = 0;
  }

  return current();
}

void AdaptiveResolutionGovernor::reset() {
  window_.fill(0.0F);
  count_ = 0;
  write_index_ = 0;
  p95_ms_ = 0.0F;
  step_index_ = max_step_index_;
  over_frames_ = 0;
  under_frames_ = 0;
  cooldown_remaining_ = 0;
}

ResolutionDecision AdaptiveResolutionGovernor::current() const {
  const float scale = kScaleSteps[step_index_];
  const MeshDimensions mesh = mesh_for_scale(scale);
  return ResolutionDecision{scale, mesh.tier, mesh.width, mesh.height, p95_ms_};
}

Dimensions AdaptiveResolutionGovernor::compute_internal_dimensions(std::uint32_t output_w,
                                                                   std::uint32_t output_h) const {
  const float scale = kScaleSteps[step_index_];
  return Dimensions{scale_even_dimension(output_w, scale), scale_even_dimension(output_h, scale)};
}

float AdaptiveResolutionGovernor::compute_p95() const {
  if (count_ == 0) {
    return 0.0F;
  }
  std::array<float, kWindowSize> scratch{};
  std::copy_n(window_.begin(), count_, scratch.begin());
  const auto rank = static_cast<std::size_t>(std::ceil(0.95 * static_cast<double>(count_)));
  const std::size_t index = std::min(rank > 0 ? rank - 1 : 0, count_ - 1);
  std::nth_element(scratch.begin(), scratch.begin() + static_cast<std::ptrdiff_t>(index),
                   scratch.begin() + static_cast<std::ptrdiff_t>(count_));
  return scratch[index];
}

} // namespace spectrae::app
