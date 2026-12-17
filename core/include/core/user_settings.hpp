#pragma once

#include "core/preset_catalog.hpp"

#include <cstdint>
#include <string>

namespace spectrae::core {

enum class VisualStyle : std::uint8_t { Milkdrop, Spectrum };

// Where sound comes from. The demo beat is missing on purpose: it lasts for one run.
enum class AudioInput : std::uint8_t { Device, Microphone };

inline constexpr int kMinBassReactionPercent = 0;
inline constexpr int kMaxBassReactionPercent = 200;

// What the user chose in the app. Likes and hidden presets are stored by IPresetRepository.
struct UserSettings {
  PlaybackPool pool = PlaybackPool::Everything;
  int auto_advance_seconds = 20; // kMinAutoAdvanceSeconds to kMaxAutoAdvanceSeconds.
  int bass_reaction_percent = 100;
  bool skip_flashing = false;
  bool keep_screen_clean = false;
  VisualStyle style = VisualStyle::Milkdrop;
  AudioInput audio_source = AudioInput::Device;
  std::string output_device{}; // Desktop only: device id, empty for the system default.
  bool show_performance = false;
  bool photosensitivity_accepted = false;
  bool first_run_done = false;

  bool operator==(const UserSettings&) const = default;
};

// Replaces every out-of-range number with its default.
[[nodiscard]] UserSettings validated(UserSettings settings);

} // namespace spectrae::core
