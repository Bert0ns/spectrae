#include "core/preset_catalog.hpp"

#include <algorithm>
#include <utility>

namespace spectrae::core {

bool PresetCatalog::add(PresetMetadata preset) {
  if (find(preset.id) != nullptr) {
    return false;
  }
  presets_.push_back(std::move(preset));
  return true;
}

const PresetMetadata* PresetCatalog::find(std::string_view id) const {
  const auto it = std::find_if(presets_.begin(), presets_.end(),
                               [id](const PresetMetadata& preset) { return preset.id == id; });
  return it == presets_.end() ? nullptr : &*it;
}

PresetMetadata* PresetCatalog::find_mutable(std::string_view id) {
  return const_cast<PresetMetadata*>(std::as_const(*this).find(id));
}

bool PresetCatalog::set_favorite(std::string_view id, bool favorite) {
  PresetMetadata* preset = find_mutable(id);
  if (preset == nullptr) {
    return false;
  }
  preset->favorite = favorite;
  return true;
}

bool PresetCatalog::set_banned(std::string_view id, bool banned) {
  PresetMetadata* preset = find_mutable(id);
  if (preset == nullptr) {
    return false;
  }
  preset->banned = banned;
  return true;
}

std::vector<const PresetMetadata*> PresetCatalog::eligible_for_tier(PresetTier max_tier) const {
  std::vector<const PresetMetadata*> eligible;
  for (const PresetMetadata& preset : presets_) {
    if (is_eligible(preset, max_tier)) {
      eligible.push_back(&preset);
    }
  }
  return eligible;
}

} // namespace spectrae::core
