#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace spectrae::core {

// Ordered from most to least portable, so `tier <= max_tier` means "runs on this device class".
enum class PresetTier : std::uint8_t { TvSafe, DesktopOnly, Blocked };

// How much a preset moves, from its measured average motion.
enum class Mood : std::uint8_t { Calm, Flow, Wild };

// What automatic changes pick from.
enum class PlaybackPool : std::uint8_t { Everything, Liked, Calm, Flow, Wild };

struct PresetMetadata {
  std::string id;
  std::string name;
  std::string path;
  PresetTier tier = PresetTier::TvSafe;
  bool favorite = false;
  bool banned = false; // Hidden by the user. Persisted.
  bool broken = false; // Failed to load or render. Only for this session, never persisted.
  std::string author{};
  std::optional<float> avg_motion = std::nullopt;         // From triage.
  std::string thumbnail{};                                // Image path, empty if there is none.
  std::optional<float> flashes_per_second = std::nullopt; // Worst second in triage.
  bool imported = false; // Added by the user, not the bundled pack.
  bool built_in = false; // Drawn by the app itself, so there is no file to export.
};

struct PresetName {
  std::string author; // Empty if the raw name has no separator.
  std::string title;
};

// Splits a community preset name such as "$$$ Royal - Mashup (13)" at the first " - ", drops a
// leading "$$$ ", and turns underscores into spaces.
[[nodiscard]] PresetName split_preset_name(std::string_view raw);

// Below 0.020 is Calm, below 0.045 is Flow, anything else is Wild. Unknown or non-finite motion
// counts as Flow.
[[nodiscard]] Mood mood_of(const PresetMetadata& preset);

// True if triage measured more than 3 flashes per second. An unknown or invalid measurement counts
// as flashing. False is no safety claim: music and transitions can flash in ways triage does not
// see.
[[nodiscard]] bool is_flashing(const PresetMetadata& preset);

[[nodiscard]] bool in_pool(const PresetMetadata& preset, PlaybackPool pool);

// True if the preset may play on a device that supports up to max_tier.
[[nodiscard]] inline bool is_eligible(const PresetMetadata& preset, PresetTier max_tier) {
  return preset.tier != PresetTier::Blocked && preset.tier <= max_tier && !preset.banned &&
         !preset.broken;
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
  bool set_broken(std::string_view id, bool broken);
  bool set_thumbnail(std::string_view id, std::string thumbnail);

  // Presets with tier <= max_tier, excluding Blocked, banned, and broken ones. Pointers stay valid
  // until the next add().
  [[nodiscard]] std::vector<const PresetMetadata*> eligible_for_tier(PresetTier max_tier) const;

  [[nodiscard]] const std::vector<PresetMetadata>& presets() const {
    return presets_;
  }

  [[nodiscard]] std::size_t size() const {
    return presets_.size();
  }

  // Monotonic counter incremented when the catalog's contents or flags actually change.
  [[nodiscard]] std::uint64_t revision() const noexcept {
    return revision_;
  }

private:
  PresetMetadata* find_mutable(std::string_view id);

  std::vector<PresetMetadata> presets_;
  std::uint64_t revision_ = 0;
};

} // namespace spectrae::core
