#pragma once

#include "core/preset_catalog.hpp"
#include "ports/i_preset_repository.hpp"

#include <filesystem>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <vector>

namespace spectrae::hosts::desktop {

// The only writer of preferences.json (likes and hidden visuals), shared by both hosts. It saves on
// a background thread, so storage never delays a frame. Use it from the render thread, except
// with_stored().
class PreferencesKeeper {
public:
  explicit PreferencesKeeper(std::filesystem::path path); // Empty: it does nothing.
  ~PreferencesKeeper();                                   // Saves what is left.

  PreferencesKeeper(const PreferencesKeeper&) = delete;
  PreferencesKeeper& operator=(const PreferencesKeeper&) = delete;
  PreferencesKeeper(PreferencesKeeper&&) = delete;
  PreferencesKeeper& operator=(PreferencesKeeper&&) = delete;

  // `inner` with its likes and hidden visuals saved here. The keeper must outlive it.
  [[nodiscard]] std::unique_ptr<ports::IPresetRepository>
  wrap(std::unique_ptr<ports::IPresetRepository> inner);

  void save(std::span<const core::PresetMetadata> presets);

  // Call once per frame. Starts a save when something changed. Returns false once when a save has
  // failed; it is tried again with the next change or flush().
  [[nodiscard]] bool tick();

  // Saves what is left now and waits. Returns false if it could not be saved.
  bool flush();

  // `presets` with the likes and hidden visuals in the file. Any thread.
  [[nodiscard]] std::vector<core::PresetMetadata>
  with_stored(std::vector<core::PresetMetadata> presets);

private:
  class Repository;
  using Changes = std::map<std::string, core::PresetMetadata, std::less<>>;

  [[nodiscard]] bool write(const Changes& changes);
  bool collect(); // Takes the result of the save that ran.

  std::filesystem::path path_;
  std::mutex file_mutex_; // Held around the file, by background threads and flush().
  Changes unsaved_;       // The latest state of each changed visual.
  Changes in_flight_;     // What `saving_` writes.
  bool failed_ = false;   // Nothing changed since a save failed.
  std::future<bool> saving_;
};

} // namespace spectrae::hosts::desktop
