#pragma once

#include "core/preset_catalog.hpp"
#include "ports/i_preset_repository.hpp"

#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace spectrae::adapters::preset_manifest {

// Presents bundled presets, built-in visuals without a file, and user-imported presets (stored in
// their own folder with their own manifest) as one catalog through IPresetRepository. Favorites and
// bans live in a separate preferences file so a bundled pack update never touches imports, likes,
// or hidden state.
class CombinedPresetRepository final : public ports::IPresetRepository {
public:
  // `bundled` may be null, and both paths may be empty: no imports, nothing stored.
  CombinedPresetRepository(std::unique_ptr<ports::IPresetRepository> bundled,
                           std::filesystem::path imported_dir,
                           std::filesystem::path preferences_path,
                           std::vector<core::PresetMetadata> built_in = {});

  [[nodiscard]] std::vector<core::PresetMetadata> list_presets() override;
  [[nodiscard]] std::optional<std::string> read_preset_text(std::string_view id) override;
  bool save_preference(std::string_view id, bool favorite, bool banned) override;
  bool save_preferences(std::span<const core::PresetMetadata> presets) override;
  bool save_thumbnail(std::string_view id, std::string_view thumbnail) override;

  [[nodiscard]] const std::filesystem::path& imported_dir() const noexcept {
    return imported_dir_;
  }
  [[nodiscard]] std::filesystem::path imported_textures_dir() const {
    return imported_dir_ / "textures";
  }

private:
  std::unique_ptr<ports::IPresetRepository> bundled_;
  std::filesystem::path imported_dir_;
  std::filesystem::path preferences_path_;
  std::vector<core::PresetMetadata> built_in_;
};

} // namespace spectrae::adapters::preset_manifest
