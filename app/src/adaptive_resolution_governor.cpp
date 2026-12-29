#include "app/adaptive_resolution_governor.hpp"

#include <algorithm>
#include <cmath>

namespace spectrae::app {
namespace {

constexpr std::uint32_t kMinInternalDimension = 64U;
// The part of a frame's time its cost may take, as the default high watermark has it at 60 fps.
constexpr float kFrameTimeShare = 0.9F;
// Two steps instead of one have to fit into this part of the high watermark, so that allowing them
// does not end in forbidding them again.
constexpr float kCatchUpShare = 0.9F;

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
  if (output_dim < 2U) {
    return output_dim;
  }
  const std::uint32_t max_even = output_dim & ~1U;
  const std::uint32_t min_even = std::min(max_even, kMinInternalDimension);
  const double scaled = static_cast<double>(output_dim) * static_cast<double>(scale);
  const auto rounded = static_cast<std::uint32_t>(std::max(0.0, std::floor(scaled + 0.5)));
  const std::uint32_t even = (rounded + 1U) & ~1U;
  return std::clamp(even, min_even, max_even);
}

} // namespace

float initial_scale_for_output(std::uint32_t width, std::uint32_t height) {
  const std::uint64_t pixels = std::uint64_t{width} * height;
  if (pixels <= kInitialScaleFullPixels) {
    return 1.0F;
  }
  return static_cast<float>(
      std::sqrt(static_cast<double>(kInitialScalePixelBudget) / static_cast<double>(pixels)));
}

AdaptiveResolutionGovernor::AdaptiveResolutionGovernor(GovernorConfig config) : config_(config) {
  const float min_scale = std::clamp(config_.min_scale, kScaleSteps.front(), kScaleSteps.back());
  const float max_scale = std::clamp(config_.max_scale, min_scale, kScaleSteps.back());
  config_.min_scale = min_scale;
  config_.max_scale = max_scale;
  config_.low_watermark_ms = std::min(config_.low_watermark_ms, config_.high_watermark_ms);
  step_down_ms_ = config_.high_watermark_ms;

  min_step_index_ = 0;
  while (min_step_index_ + 1 < kScaleSteps.size() && kScaleSteps[min_step_index_] < min_scale) {
    ++min_step_index_;
  }
  max_step_index_ = kScaleSteps.size() - 1;
  while (max_step_index_ > min_step_index_ && kScaleSteps[max_step_index_] > max_scale) {
    --max_step_index_;
  }
  initial_step_index_ = max_step_index_;
  while (initial_step_index_ > min_step_index_ &&
         kScaleSteps[initial_step_index_] > config_.initial_scale) {
    --initial_step_index_;
  }
  step_index_ = initial_step_index_;
}

void AdaptiveResolutionGovernor::set_frame_limit_fps(int fps) {
  step_down_ms_ = fps > 0 ? std::max(config_.high_watermark_ms,
                                     kFrameTimeShare * 1000.0F / static_cast<float>(fps))
                          : config_.high_watermark_ms;
  if (step_down_ms_ > config_.high_watermark_ms) {
    catch_up_ = true;
  }
}

bool AdaptiveResolutionGovernor::set_scale_held(bool held) {
  if (scale_held_ == held) {
    return false;
  }
  scale_held_ = held;
  count_ = 0;
  write_index_ = 0;
  p95_ms_ = 0.0F;
  over_frames_ = 0;
  under_frames_ = 0;
  return true;
}

ResolutionDecision AdaptiveResolutionGovernor::observe(float frame_ms) {
  if (!std::isfinite(frame_ms) || frame_ms < 0.0F) {
    return current();
  }
  window_[write_index_] = frame_ms;
  write_index_ = (write_index_ + 1) % kWindowSize;
  if (count_ < kWindowSize) {
    ++count_;
  }
  p95_ms_ = compute_p95();
  if (2.0F * p95_ms_ <= kCatchUpShare * step_down_ms_) {
    catch_up_ = true;
  } else if (p95_ms_ > step_down_ms_ && step_down_ms_ <= config_.high_watermark_ms) {
    catch_up_ = false;
  }

  if (cooldown_remaining_ > 0) {
    --cooldown_remaining_;
    over_frames_ = 0;
    under_frames_ = 0;
    return current();
  }
  if (scale_held_) {
    return current();
  }

  const std::uint32_t down_hold = std::max<std::uint32_t>(config_.down_hold_frames, 1U);
  const std::uint32_t up_hold = std::max<std::uint32_t>(config_.up_hold_frames, 1U);

  if (p95_ms_ > step_down_ms_) {
    ++over_frames_;
    under_frames_ = 0;
    if (over_frames_ >= down_hold) {
      if (step_index_ > min_step_index_) {
        --step_index_;
        cooldown_remaining_ = config_.cooldown_frames;
        // Discard pre-change timings so stale frames from the heavier scale do not cascade.
        count_ = 0;
        write_index_ = 0;
      } else {
        catch_up_ = false;
      }
      over_frames_ = 0;
    }
  } else if (p95_ms_ < config_.low_watermark_ms) {
    if (step_index_ < max_step_index_) {
      // The highest step whose projected load stays under the high watermark, in one go: every
      // change makes the engine reallocate its targets, a 25 to 100 ms stall on the reference
      // phone. Pixel fill-rate scales roughly quadratically with render scale, so stepping into
      // more load than that would oscillate.
      std::size_t target = step_index_;
      while (target < max_step_index_) {
        const float ratio = kScaleSteps[target + 1U] / kScaleSteps[step_index_];
        if (p95_ms_ * ratio * ratio >= config_.high_watermark_ms) {
          break;
        }
        ++target;
      }
      if (target > step_index_) {
        ++under_frames_;
        over_frames_ = 0;
        if (under_frames_ >= up_hold) {
          step_index_ = target;
          cooldown_remaining_ = config_.cooldown_frames;
          count_ = 0;
          write_index_ = 0;
          under_frames_ = 0;
        }
      } else {
        under_frames_ = 0;
        over_frames_ = 0;
      }
    } else {
      under_frames_ = 0;
      over_frames_ = 0;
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
  step_index_ = initial_step_index_;
  over_frames_ = 0;
  under_frames_ = 0;
  cooldown_remaining_ = 0;
  scale_held_ = false;
  catch_up_ = true;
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
  const std::size_t rank = (count_ * 95U + 99U) / 100U;
  const std::size_t index = std::min(rank > 0U ? rank - 1U : 0U, count_ - 1U);
  std::nth_element(scratch.begin(), scratch.begin() + static_cast<std::ptrdiff_t>(index),
                   scratch.begin() + static_cast<std::ptrdiff_t>(count_));
  return scratch[index];
}

} // namespace spectrae::app
