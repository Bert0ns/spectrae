#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace spectrae::core {

// Second-order low shelf (150 Hz corner) behind the "Reaction to bass" setting. The percentage is
// linear in dB on each side of 100%: 0% is -12 dB, 100% is 0 dB, 200% is +6 dB. Away from 100% the
// output is always finite and within -1 to 1; at 100% the samples are not touched at all.
class BassShelf {
public:
  // Allocates the per-channel state, so call it outside the render path. A format that did not
  // change keeps the state.
  void set_format(std::uint32_t sample_rate, std::uint32_t channels);

  // Clamped to the range of UserSettings::bass_reaction_percent. The gain glides there over 50 ms
  // of processed audio.
  void set_percent(int percent);
  [[nodiscard]] int percent() const {
    return percent_;
  }

  // Filters whole interleaved frames in place. Never allocates.
  void process(std::span<float> interleaved);

private:
  // Integrators of a topology-preserving state variable filter, which stays stable and click-free
  // while its gain moves.
  struct ChannelState {
    float band = 0.0F;
    float low = 0.0F;
  };

  struct Coefficients {
    float a1 = 0.0F;
    float a2 = 0.0F;
    float a3 = 0.0F;
    float band_mix = 0.0F;
    float low_mix = 0.0F;
  };

  [[nodiscard]] Coefficients coefficients() const;
  void start_glide();

  std::vector<ChannelState> state_;
  std::uint32_t sample_rate_ = 0;
  int percent_ = 100;
  float gain_db_ = 0.0F;
  float target_db_ = 0.0F;
  float step_db_ = 0.0F; // Per audio frame, signed.
  float warped_corner_ = 0.0F;
};

} // namespace spectrae::core
