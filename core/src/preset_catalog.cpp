#include "core/preset_catalog.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace spectrae::core {
namespace {

constexpr float kFlowMinMotion = 0.020F;
constexpr float kWildMinMotion = 0.045F;
constexpr float kMaxFlashesPerSecond = 3.0F; // WCAG 2.2, success criterion 2.3.1.

} // namespace

PresetName split_preset_name(std::string_view raw) {
  constexpr std::string_view kPrefix = "$$$ ";
  constexpr std::string_view kSeparator = " - ";
  if (raw.starts_with(kPrefix)) {
    raw.remove_prefix(kPrefix.size());
  }
  PresetName name;
  if (const std::size_t at = raw.find(kSeparator); at != std::string_view::npos) {
    name.author = raw.substr(0, at);
    raw.remove_prefix(at + kSeparator.size());
  }
  name.title = raw;
  std::replace(name.author.begin(), name.author.end(), '_', ' ');
  std::replace(name.title.begin(), name.title.end(), '_', ' ');
  return name;
}

Mood mood_of(const PresetMetadata& preset) {
  if (!preset.avg_motion || !std::isfinite(*preset.avg_motion)) {
    return Mood::Flow;
  }
  if (*preset.avg_motion < kFlowMinMotion) {
    return Mood::Calm;
  }
  return *preset.avg_motion < kWildMinMotion ? Mood::Flow : Mood::Wild;
}

bool is_flashing(const PresetMetadata& preset) {
  // Written so that NaN counts as flashing.
  return !preset.flashes_per_second || !(*preset.flashes_per_second >= 0.0F &&
                                         *preset.flashes_per_second <= kMaxFlashesPerSecond);
}

bool in_pool(const PresetMetadata& preset, PlaybackPool pool) {
  switch (pool) {
  case PlaybackPool::Everything:
    return true;
  case PlaybackPool::Liked:
    return preset.favorite;
  case PlaybackPool::Calm:
    return mood_of(preset) == Mood::Calm;
  case PlaybackPool::Flow:
    return mood_of(preset) == Mood::Flow;
  case PlaybackPool::Wild:
    return mood_of(preset) == Mood::Wild;
  }
  return true;
}

bool PresetCatalog::add(PresetMetadata preset) {
  if (find(preset.id) != nullptr) {
    return false;
  }
  presets_.push_back(std::move(preset));
  ++revision_;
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
  if (preset->favorite != favorite) {
    preset->favorite = favorite;
    ++revision_;
  }
  return true;
}

bool PresetCatalog::set_banned(std::string_view id, bool banned) {
  PresetMetadata* preset = find_mutable(id);
  if (preset == nullptr) {
    return false;
  }
  if (preset->banned != banned) {
    preset->banned = banned;
    ++revision_;
  }
  return true;
}

bool PresetCatalog::set_broken(std::string_view id, bool broken) {
  PresetMetadata* preset = find_mutable(id);
  if (preset == nullptr) {
    return false;
  }
  if (preset->broken != broken) {
    preset->broken = broken;
    ++revision_;
  }
  return true;
}

bool PresetCatalog::set_thumbnail(std::string_view id, std::string thumbnail) {
  PresetMetadata* preset = find_mutable(id);
  if (preset == nullptr) {
    return false;
  }
  if (preset->thumbnail != thumbnail) {
    preset->thumbnail = std::move(thumbnail);
    ++revision_;
  }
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
