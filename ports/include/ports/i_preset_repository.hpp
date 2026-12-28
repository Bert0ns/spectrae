#pragma once

#include "core/preset_catalog.hpp"

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace spectrae::ports {

// Storage for the curated preset manifest and preset sources.
class IPresetRepository {
public:
  virtual ~IPresetRepository() = default;

  // All presets in manifest order, including blocked ones (the catalog filters them).
  virtual std::vector<core::PresetMetadata> list_presets() = 0;

  // The preset's source text, or nullopt if the id is unknown or unreadable.
  virtual std::optional<std::string> read_preset_text(std::string_view id) = 0;

  // Persists a preset's favorite and ban flags. Default returns false for read-only repositories.
  virtual bool save_preference(std::string_view /*id*/, bool /*favorite*/, bool /*banned*/) {
    return false;
  }

  // Persists a batch of preference flags.
  virtual bool save_preferences(std::span<const core::PresetMetadata> presets) {
    bool saved = true;
    for (const auto& preset : presets) {
      saved = save_preference(preset.id, preset.favorite, preset.banned) && saved;
    }
    return saved;
  }

  // Persists a newly captured thumbnail path for an imported preset. Default returns false.
  virtual bool save_thumbnail(std::string_view /*id*/, std::string_view /*thumbnail*/) {
    return false;
  }
};

} // namespace spectrae::ports
