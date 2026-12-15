#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace spectrae::core {

// Ordered from most to least portable, so `tier <= max_tier` means "runs on this device class".
enum class PresetTier : std::uint8_t { TvSafe, DesktopOnly, Blocked };

struct PresetMetadata {
  std::string id;
  std::string name;
  std::string path;
  PresetTier tier = PresetTier::TvSafe;
  bool favorite = false;
  bool banned = false;
};

// True if the preset may play on a device that supports up to max_tier.
[[nodiscard]] inline bool is_eligible(const PresetMetadata& preset, PresetTier max_tier) {
  return preset.tier != PresetTier::Blocked && preset.tier <= max_tier && !preset.banned;
}

// Presets in insertion order. Iteration order is part of the contract: the scheduler's
// deterministic picks depend on it.
class PresetCatalog {
public:
  // Returns false and keeps the existing entry if the id is already present.
  bool add(PresetMetadata preset);

  [[nodiscard]] const PresetMetadata* find(std::string_view id) const;

  // Return false if the id is unknown.
  bool set_favorite(std::string_view id, bool favorite);
  bool set_banned(std::string_view id, bool banned);

  // Presets with tier <= max_tier, excluding Blocked and banned ones. Pointers stay valid until
  // the next add().
  [[nodiscard]] std::vector<const PresetMetadata*> eligible_for_tier(PresetTier max_tier) const;

  [[nodiscard]] const std::vector<PresetMetadata>& presets() const {
    return presets_;
  }

  [[nodiscard]] std::size_t size() const {
    return presets_.size();
  }

private:
  PresetMetadata* find_mutable(std::string_view id);

  std::vector<PresetMetadata> presets_;
};

} // namespace spectrae::core
