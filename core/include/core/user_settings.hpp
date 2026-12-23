#pragma once

#include "core/preset_catalog.hpp"

#include <array>
#include <string>

namespace spectrae::core {

inline constexpr int kMinBassReactionPercent = 0;
inline constexpr int kMaxBassReactionPercent = 200;
// 0 is no limit. In the order Settings offers them.
inline constexpr std::array<int, 5> kFrameLimits{0, 180, 120, 60, 30};

// What the user chose in the app. Likes and hidden presets are stored by IPresetRepository.
// The microphone and the demo beat are missing on purpose: a choice of them lasts for one run.
struct UserSettings {
  PlaybackPool pool = PlaybackPool::Everything;
  int auto_advance_seconds = 20; // kMinAutoAdvanceSeconds to kMaxAutoAdvanceSeconds.
  int bass_reaction_percent = 100;
  bool skip_flashing = false;
  bool keep_screen_clean = false;
  std::string output_device{}; // Desktop only: device id, empty for the system default.
  bool show_performance = false;
  bool vsync = true;       // Desktop only: Android always follows the display.
  int frame_limit_fps = 0; // One of kFrameLimits.
  bool photosensitivity_accepted = false;
  bool first_run_done = false;
  // The file still holds the old Spectrum style, from before Spectrum bars was a visual. The next
  // start opens on Spectrum bars with Stay on, and clears this.
  bool open_on_spectrum_bars = false;

  bool operator==(const UserSettings&) const = default;
};

// Replaces every number that is no valid choice with its default.
[[nodiscard]] UserSettings validated(UserSettings settings);

} // namespace spectrae::core
