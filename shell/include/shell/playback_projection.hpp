#pragma once

#include "app/director.hpp"
#include "core/preset_catalog.hpp"
#include "core/user_settings.hpp"
#include "ui/ui_state.hpp"

#include <cstdint>
#include <string>

namespace spectrae::shell {

// What the UI calls a visual: its name, or its id without one.
[[nodiscard]] const std::string& title_of(const core::PresetMetadata& preset);

// Lists `state.visuals` through `state.library_filter`. Keeps the counts of the current list, so
// call it only while `visuals` has not changed since.
void filter_library(ui::UiState& state);

// The part of UiState that comes from the Director. Used on the host's render/input thread.
class PlaybackProjection {
public:
  // The current visual, like, Stay, countdown, pool, counts, and on What plays next the mood
  // pictures. Without a director there is no visual, and `settings` gives the pool.
  static void project_playback(ui::UiState& state, const app::Director* director,
                               const core::UserSettings& settings);

  // All playable visuals and the hidden ones, in stable catalog order, so switching between them
  // never reorders rows or resets the user's scroll position. Returns true if the list was rebuilt,
  // which it is only after the catalog changed.
  bool project_library(ui::UiState& state, const app::Director& director);

  // Drops the lists of the director, whose ids mean nothing to the next one. Call it for every
  // change of director.
  void forget_visuals(ui::UiState& state);

  // Goes up when `visuals` changes, so it can be compared without copying the list.
  [[nodiscard]] std::uint64_t visuals_revision() const {
    return visuals_revision_;
  }

private:
  std::uint64_t visuals_revision_ = 0;
  const core::PresetCatalog* catalog_ = nullptr; // The one listed, null for none.
  std::uint64_t catalog_revision_ = 0;
};

} // namespace spectrae::shell
