#pragma once

#include "core/preset_catalog.hpp"
#include "ports/i_preset_repository.hpp"

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace spectrae::adapters::preset_manifest {

// Presents bundled presets and user-imported presets (stored in their own folder with their own
// manifest) as one catalog through IPresetRepository. Favorites and bans live in a separate
// preferences file so a bundled pack update never touches imports, likes, or hidden state.
class CombinedPresetRepository final : public ports::IPresetRepository {
public:
  CombinedPresetRepository(std::unique_ptr<ports::IPresetRepository> bundled,
                           std::filesystem::path imported_dir,
                           std::filesystem::path preferences_path);

  [[nodiscard]] std::vector<core::PresetMetadata> list_presets() override;
  [[nodiscard]] std::optional<std::string> read_preset_text(std::string_view id) override;
  bool save_preference(std::string_view id, bool favorite, bool banned) override;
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
};

} // namespace spectrae::adapters::preset_manifest
