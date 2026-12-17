#pragma once

#include "app/director.hpp"
#include "core/user_settings.hpp"
#include "ports/i_settings_store.hpp"

#include <cstdint>
#include <future>
#include <memory>

namespace spectrae::hosts::desktop {

// The settings in use, shared by both hosts. Loads them once and saves changes on a background
// thread, so storage never delays a frame. Not thread-safe: use it from the render thread.
class SettingsKeeper {
public:
  static constexpr double kMinSaveIntervalSeconds = 1.0;

  // Without a store (selftests, no writable place) it starts with the defaults and saves nothing.
  explicit SettingsKeeper(std::unique_ptr<ports::ISettingsStore> store);
  ~SettingsKeeper(); // Saves what is left.

  SettingsKeeper(const SettingsKeeper&) = delete;
  SettingsKeeper& operator=(const SettingsKeeper&) = delete;
  SettingsKeeper(SettingsKeeper&&) = delete;
  SettingsKeeper& operator=(SettingsKeeper&&) = delete;

  [[nodiscard]] const core::UserSettings& settings() const {
    return settings_;
  }
  void update(core::UserSettings settings);

  // Call once per frame. Starts a save at most once per kMinSaveIntervalSeconds, and only after a
  // change. A failed save is tried again with the next change or flush().
  void tick(double dt_seconds);

  // Saves pending changes now and waits. Call it on pause and quit. Returns false if they could not
  // be saved.
  bool flush();

private:
  std::unique_ptr<ports::ISettingsStore> store_;
  core::UserSettings settings_;
  bool changed_ = false; // Not handed to the store yet.
  bool failed_ = false;  // The last save did not work.
  double since_save_ = kMinSaveIntervalSeconds;
  std::future<bool> saving_;
};

// Sets the pace, the pool, and the flashing filter. A pool without playable presets leaves the
// director's pool as it is; one that only the filter empties is kept, and falls back to Everything.
// Call it before the first preset is picked.
void apply_settings(app::Director& director, const core::UserSettings& settings);

// Keeps `skip_flashing` applied to the MilkDrop presets, and lets Spectrum bars stand in while the
// user hid or skips every one of them. The stand-in is not the user's choice of style, so hosts do
// not store it.
class SpectrumStandIn {
public:
  enum class Switch : std::uint8_t { None, ToSpectrum, ToMilkdrop };

  // Call it once per frame before rendering, and show the engine it names. `milkdrop` is the
  // director of the MilkDrop engine, null when that is not built.
  [[nodiscard]] Switch update(app::Director* milkdrop, bool milkdrop_shown,
                              const core::UserSettings& settings);

private:
  bool standing_in_ = false;
};

} // namespace spectrae::hosts::desktop
