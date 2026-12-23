#include "core/user_settings.hpp"

#include "core/scheduler.hpp"

#include <algorithm>

namespace spectrae::core {

UserSettings validated(UserSettings settings) {
  const UserSettings defaults;
  if (settings.auto_advance_seconds < kMinAutoAdvanceSeconds ||
      settings.auto_advance_seconds > kMaxAutoAdvanceSeconds) {
    settings.auto_advance_seconds = defaults.auto_advance_seconds;
  }
  if (settings.bass_reaction_percent < kMinBassReactionPercent ||
      settings.bass_reaction_percent > kMaxBassReactionPercent) {
    settings.bass_reaction_percent = defaults.bass_reaction_percent;
  }
  if (std::find(kFrameLimits.begin(), kFrameLimits.end(), settings.frame_limit_fps) ==
      kFrameLimits.end()) {
    settings.frame_limit_fps = defaults.frame_limit_fps;
  }
  return settings;
}

} // namespace spectrae::core
