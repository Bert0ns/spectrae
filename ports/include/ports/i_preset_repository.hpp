#pragma once

#include "core/preset_catalog.hpp"

#include <optional>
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
};

} // namespace spectrae::ports
