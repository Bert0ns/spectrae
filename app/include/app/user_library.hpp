#pragma once

#include "app/director.hpp"
#include "core/preset_catalog.hpp"
#include "ports/i_preset_repository.hpp"
#include "ports/i_visualizer_engine.hpp"

#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace spectrae::app {

// The user's likes, hidden presets, and imports. Changes the catalog that Director picks from and
// stores each change in the repository. Used on the render thread, like Director.
class UserLibrary {
public:
  // `catalog` is the one `director` plays. All of them must outlive the library.
  UserLibrary(core::PresetCatalog& catalog, Director& director,
              ports::IPresetRepository* repository = nullptr,
              const ports::IVisualizerEngine* engine = nullptr);

  UserLibrary(const UserLibrary&) = delete;
  UserLibrary& operator=(const UserLibrary&) = delete;
  UserLibrary(UserLibrary&&) = delete;
  UserLibrary& operator=(UserLibrary&&) = delete;

  // Likes or unlikes the current preset. Returns false if there is none or the change could not be
  // persisted.
  bool toggle_favorite();
  // Returns false if the id is unknown or the change could not be persisted.
  bool set_favorite(std::string_view id, bool favorite);
  // Likes all of them with one save. Returns false if an id is unknown or the change could not be
  // persisted.
  bool like(std::span<const std::string> ids);

  // Hides the current preset, see hide(). Returns false if there is none.
  bool ban_current();
  // Hides presets and persists it, then changes away from the current one if it is among them.
  // Returns false if an id is unknown or a change could not be persisted.
  bool hide(std::span<const std::string> ids);
  // Lifts a user ban and persists it; does not change the current preset. Returns false if the
  // preset is not hidden or the change could not be persisted.
  bool unhide(std::string_view id);
  // Lifts every user ban. Returns false if any change could not be persisted.
  bool unhide_all();

  // Adds the presets of an import that the catalog does not have yet. An engine that cannot play
  // MilkDrop presets gets none.
  void add_imported(std::vector<core::PresetMetadata> presets);
  // Updates a preset's thumbnail path in the catalog and persists it if the repository supports it.
  bool set_preset_thumbnail(std::string_view id, std::string thumbnail);

  // Presets hidden by the user. Presets that failed to load do not count.
  [[nodiscard]] std::size_t hidden_count() const;
  // Non-blocked, non-hidden liked presets.
  [[nodiscard]] std::size_t liked_count() const;
  // The liked presets that have a file, which is what an export can hold.
  [[nodiscard]] std::size_t exportable_count() const;

  [[nodiscard]] const core::PresetCatalog& catalog() const;

private:
  bool save_preference(std::string_view id);

  core::PresetCatalog& catalog_;
  Director& director_;
  ports::IPresetRepository* repository_ = nullptr;
  const ports::IVisualizerEngine* engine_ = nullptr;
};

} // namespace spectrae::app
