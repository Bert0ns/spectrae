#include "app/user_library.hpp"

#include <algorithm>
#include <utility>

namespace spectrae::app {

UserLibrary::UserLibrary(core::PresetCatalog& catalog, Director& director,
                         ports::IPresetRepository* repository,
                         const ports::IVisualizerEngine* engine)
    : catalog_(catalog), director_(director), repository_(repository), engine_(engine) {}

bool UserLibrary::toggle_favorite() {
  const core::PresetMetadata* preset = director_.current_preset();
  return preset != nullptr && set_favorite(preset->id, !preset->favorite);
}

bool UserLibrary::set_favorite(std::string_view id, bool favorite) {
  return catalog_.set_favorite(id, favorite) && save_preference(id);
}

bool UserLibrary::like(std::span<const std::string> ids) {
  bool saved = true;
  std::vector<core::PresetMetadata> changed;
  for (const std::string& id : ids) {
    if (catalog_.set_favorite(id, true)) {
      changed.push_back(*catalog_.find(id));
    } else {
      saved = false;
    }
  }
  if (!changed.empty() && repository_ != nullptr) {
    saved = repository_->save_preferences(changed) && saved;
  }
  return saved;
}

bool UserLibrary::ban_current() {
  const core::PresetMetadata* preset = director_.current_preset();
  if (preset == nullptr) {
    return false;
  }
  const std::string id = preset->id;
  return hide({&id, 1});
}

bool UserLibrary::hide(std::span<const std::string> ids) {
  bool saved = true;
  std::vector<core::PresetMetadata> changed;
  for (const std::string& id : ids) {
    catalog_.set_banned(id, true);
    if (const auto* preset = catalog_.find(id)) {
      changed.push_back(*preset);
    } else {
      saved = false;
    }
  }
  if (!changed.empty() && repository_ != nullptr) {
    saved = repository_->save_preferences(changed) && saved;
  }
  director_.leave_hidden_preset();
  return saved;
}

bool UserLibrary::unhide(std::string_view id) {
  const core::PresetMetadata* preset = catalog_.find(id);
  if (preset == nullptr || !preset->banned) {
    return false;
  }
  catalog_.set_banned(id, false);
  return save_preference(id);
}

bool UserLibrary::unhide_all() {
  std::vector<core::PresetMetadata> changed;
  for (const core::PresetMetadata& preset : catalog_.presets()) {
    if (preset.banned) {
      catalog_.set_banned(preset.id, false);
      changed.push_back(preset);
    }
  }
  return changed.empty() || repository_ == nullptr || repository_->save_preferences(changed);
}

void UserLibrary::add_imported(std::vector<core::PresetMetadata> presets) {
  if (engine_ != nullptr && !engine_->capabilities().supports_milkdrop_presets) {
    return;
  }
  for (core::PresetMetadata& preset : presets) {
    catalog_.add(std::move(preset));
  }
}

bool UserLibrary::set_preset_thumbnail(std::string_view id, std::string thumbnail) {
  if (!catalog_.set_thumbnail(id, thumbnail)) {
    return false;
  }
  if (repository_ != nullptr) {
    repository_->save_thumbnail(id, thumbnail);
  }
  return true;
}

std::size_t UserLibrary::hidden_count() const {
  const std::vector<core::PresetMetadata>& presets = catalog_.presets();
  return static_cast<std::size_t>(
      std::count_if(presets.begin(), presets.end(),
                    [](const core::PresetMetadata& preset) { return preset.banned; }));
}

std::size_t UserLibrary::liked_count() const {
  const std::vector<core::PresetMetadata>& presets = catalog_.presets();
  return static_cast<std::size_t>(
      std::count_if(presets.begin(), presets.end(), [](const core::PresetMetadata& preset) {
        return preset.favorite && !preset.banned && preset.tier != core::PresetTier::Blocked;
      }));
}

std::size_t UserLibrary::exportable_count() const {
  const std::vector<core::PresetMetadata>& presets = catalog_.presets();
  return static_cast<std::size_t>(
      std::count_if(presets.begin(), presets.end(), [](const core::PresetMetadata& preset) {
        return preset.favorite && !preset.banned && !preset.built_in &&
               preset.tier != core::PresetTier::Blocked;
      }));
}

const core::PresetCatalog& UserLibrary::catalog() const {
  return catalog_;
}

bool UserLibrary::save_preference(std::string_view id) {
  const core::PresetMetadata* preset = catalog_.find(id);
  return preset != nullptr &&
         (repository_ == nullptr ||
          repository_->save_preference(preset->id, preset->favorite, preset->banned));
}

} // namespace spectrae::app
