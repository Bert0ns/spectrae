#pragma once

#include "core/user_settings.hpp"

namespace spectrae::ports {

// Persistent storage for the user's settings. Calls may come from different threads, but never
// overlap.
class ISettingsStore {
public:
  virtual ~ISettingsStore() = default;

  // Always returns usable settings: anything missing or invalid has its default.
  virtual core::UserSettings load() = 0;

  // Returns false if the settings could not be written; what was stored before is then unchanged.
  virtual bool save(const core::UserSettings& settings) = 0;
};

} // namespace spectrae::ports
