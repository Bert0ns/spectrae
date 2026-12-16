#pragma once

#include "core/clock.hpp"
#include "core/preset_catalog.hpp"
#include "core/rng.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace spectrae::core {

struct SchedulerConfig {
  double auto_advance_seconds = 20.0;
  double transition_seconds = 3.0;
  float favorite_weight = 3.0F;
  PresetTier max_tier = PresetTier::DesktopOnly;
};

struct PresetChange {
  std::string preset_id;
  double transition_seconds = 0.0;
};

// Auto-DJ: decides which preset plays next. Driven only by FrameTime and a seeded SplitMix64, so
// the same seed and frame sequence always produce the same picks.
class Scheduler {
public:
  // The catalog must outlive the scheduler. Eligibility is re-read on every pick, so bans and
  // favorites take effect immediately.
  Scheduler(const PresetCatalog& catalog, SchedulerConfig config, std::uint64_t seed);

  // Call once per frame. Picks the first preset on the first call, then advances every
  // auto_advance_seconds unless locked.
  std::optional<PresetChange> update(const FrameTime& time);

  // Manual skip; works even when locked and restarts the auto-advance timer.
  std::optional<PresetChange> next();

  // Returns to the most recent earlier preset that is still eligible.
  std::optional<PresetChange> previous();

  // Jumps directly to an eligible preset by id; works even when locked and restarts the
  // auto-advance timer. Returns nullopt if unknown or ineligible.
  std::optional<PresetChange> select_preset(std::string_view preset_id);

  // While locked, update() never advances on its own.
  void set_locked(bool locked) {
    locked_ = locked;
  }

  [[nodiscard]] bool locked() const {
    return locked_;
  }

  // Empty until the first pick.
  [[nodiscard]] const std::string& current() const {
    return current_;
  }

private:
  std::optional<std::string> pick();
  void push_history(std::string_view next_id);
  PresetChange switch_to(std::string id);

  const PresetCatalog& catalog_;
  SchedulerConfig config_;
  SplitMix64 rng_;
  std::string current_;
  std::vector<std::string> history_;
  double now_seconds_ = 0.0;
  double last_switch_seconds_ = 0.0;
  bool locked_ = false;
};

} // namespace spectrae::core
