#include "core/bass_shelf.hpp"

#include "core/user_settings.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace spectrae::core {
namespace {

constexpr float kCornerHz = 150.0F;
constexpr float kDamping = std::numbers::sqrt2_v<float>; // 1 / Q of a Butterworth section.
constexpr float kMaxCutDb = -12.0F;
constexpr float kMaxBoostDb = 6.0F;
constexpr float kGlideSeconds = 0.05F;
constexpr float kSilence = 1e-15F; // Below this the state only costs denormal arithmetic.

float percent_to_db(int percent) {
  const float offset = static_cast<float>(percent - 100) / 100.0F;
  return offset < 0.0F ? -offset * kMaxCutDb : offset * kMaxBoostDb;
}

} // namespace

void BassShelf::set_format(std::uint32_t sample_rate, std::uint32_t channels) {
  if (sample_rate == sample_rate_ && channels == state_.size()) {
    return;
  }
  sample_rate_ = sample_rate;
  state_.assign(channels, ChannelState{});
  if (sample_rate_ > 0U) {
    const float rate = static_cast<float>(sample_rate_);
    const float corner = std::min(kCornerHz, 0.25F * rate); // Stays below Nyquist at any rate.
    warped_corner_ = std::tan(std::numbers::pi_v<float> * corner / rate);
  }
  start_glide();
}

void BassShelf::set_percent(int percent) {
  percent = std::clamp(percent, kMinBassReactionPercent, kMaxBassReactionPercent);
  if (percent == percent_) {
    return;
  }
  percent_ = percent;
  target_db_ = percent_to_db(percent);
  start_glide();
}

void BassShelf::start_glide() {
  if (sample_rate_ == 0U) {
    return; // set_format() starts it.
  }
  step_db_ = (target_db_ - gain_db_) / (kGlideSeconds * static_cast<float>(sample_rate_));
}

BassShelf::Coefficients BassShelf::coefficients() const {
  const float a = std::pow(10.0F, gain_db_ / 40.0F); // Square root of the shelf's linear gain.
  const float g = warped_corner_ / std::sqrt(a);
  Coefficients c;
  c.a1 = 1.0F / (1.0F + g * (g + kDamping));
  c.a2 = g * c.a1;
  c.a3 = g * c.a2;
  c.band_mix = kDamping * (a - 1.0F);
  c.low_mix = a * a - 1.0F;
  return c;
}

void BassShelf::process(std::span<float> interleaved) {
  const std::size_t channels = state_.size();
  if (channels == 0 || sample_rate_ == 0U || (gain_db_ == 0.0F && target_db_ == 0.0F)) {
    return;
  }

  Coefficients c = coefficients();
  const std::size_t frames = interleaved.size() / channels;
  for (std::size_t i = 0; i < frames; ++i) {
    if (gain_db_ != target_db_) {
      const float remaining = target_db_ - gain_db_;
      gain_db_ = std::abs(remaining) <= std::abs(step_db_) ? target_db_ : gain_db_ + step_db_;
      c = coefficients();
    }
    for (std::size_t ch = 0; ch < channels; ++ch) {
      float& sample = interleaved[i * channels + ch];
      ChannelState& s = state_[ch];
      const float in = std::isfinite(sample) ? std::clamp(sample, -1.0F, 1.0F) : 0.0F;
      const float v3 = in - s.low;
      const float band = c.a1 * s.band + c.a2 * v3;
      const float low = s.low + c.a2 * s.band + c.a3 * v3;
      s.band = 2.0F * band - s.band;
      s.low = 2.0F * low - s.low;
      sample = std::clamp(in + c.band_mix * band + c.low_mix * low, -1.0F, 1.0F);
    }
  }

  const bool bypassed = gain_db_ == 0.0F && target_db_ == 0.0F;
  for (ChannelState& s : state_) {
    // The state is not updated while bypassed, so the next change starts from silence.
    if (bypassed || (std::abs(s.band) < kSilence && std::abs(s.low) < kSilence)) {
      s = ChannelState{};
    }
  }
}

} // namespace spectrae::core
