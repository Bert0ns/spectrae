#pragma once

#include "core/preset_catalog.hpp"
#include "ports/i_preset_repository.hpp"

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace spectrae::adapters::preset_manifest {

// Reads curated tiered presets from manifest.json and overlays/persists user favorite and ban
// flags in a separate preferences JSON file. Never modifies manifest.json.
class PresetManifestRepository final : public ports::IPresetRepository {
public:
  PresetManifestRepository(std::filesystem::path manifest_path,
                           std::filesystem::path preferences_path);

  [[nodiscard]] std::vector<core::PresetMetadata> list_presets() override;
  [[nodiscard]] std::optional<std::string> read_preset_text(std::string_view id) override;
  bool save_preference(std::string_view id, bool favorite, bool banned) override;
  bool save_preferences(std::span<const core::PresetMetadata> presets) override;

private:
  std::filesystem::path manifest_path_;
  std::filesystem::path preferences_path_;
};

} // namespace spectrae::adapters::preset_manifest
