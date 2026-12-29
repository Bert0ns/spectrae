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

inline constexpr int kMinAutoAdvanceSeconds = 5;
inline constexpr int kMaxAutoAdvanceSeconds = 3600;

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
  // auto_advance_seconds unless locked or paused. Automatic changes and next() pick inside the
  // pool, or from every eligible preset while the pool has none. When nothing at all may be picked,
  // current() becomes empty and update() picks again as soon as something may.
  std::optional<PresetChange> update(const FrameTime& time);

  // Manual skip; works even when locked and restarts the auto-advance timer.
  std::optional<PresetChange> next();

  // The preset that next() or an automatic change would pick now, or empty if nothing may be
  // picked. Changes nothing, not even the random sequence.
  [[nodiscard]] std::optional<std::string> peek_next() const;

  // Returns to the most recent earlier preset that is still eligible, inside the pool or not.
  // Leaves out flashing presets while they are skipped.
  std::optional<PresetChange> previous();

  // Jumps directly to an eligible preset by id; works even when locked and restarts the
  // auto-advance timer. The preset may be outside the pool; the next change returns to the pool.
  // Returns nullopt if unknown or ineligible.
  std::optional<PresetChange> select_preset(std::string_view preset_id);

  // While locked, update() never advances on its own.
  void set_locked(bool locked) {
    locked_ = locked;
  }

  [[nodiscard]] bool locked() const {
    return locked_;
  }

  // Takes effect on the next pick.
  void set_pool(PlaybackPool pool) {
    pool_ = pool;
  }

  [[nodiscard]] PlaybackPool pool() const {
    return pool_;
  }

  // Leaves flashing presets out of every pool, next(), and previous(). select_preset() still plays
  // them. Takes effect on the next pick.
  void set_skip_flashing(bool skip) {
    skip_flashing_ = skip;
  }

  [[nodiscard]] bool skip_flashing() const {
    return skip_flashing_;
  }

  // True if an automatic change may pick the preset while this pool is chosen.
  [[nodiscard]] bool may_pick(const PresetMetadata& preset, PlaybackPool pool) const;

  // True if the pool holds at least one preset that may be picked.
  [[nodiscard]] bool has_eligible_in(PlaybackPool pool) const;

  // True if nothing may be picked although some presets work: the user hid or skips all of them.
  [[nodiscard]] bool emptied_by_user() const;

  // Clamped to kMinAutoAdvanceSeconds to kMaxAutoAdvanceSeconds; non-finite values are ignored. The
  // time already played counts toward the new interval.
  void set_auto_advance_seconds(double seconds);

  [[nodiscard]] double auto_advance_seconds() const {
    return config_.auto_advance_seconds;
  }

  // Freezes the time left until the next automatic change without locking. Manual changes still
  // work and restart the (frozen) countdown.
  void set_paused(bool paused_now);

  [[nodiscard]] bool paused() const {
    return paused_elapsed_.has_value();
  }

  // Time left as of the last update(). Empty while locked or before the first pick.
  [[nodiscard]] std::optional<double> seconds_until_next() const;

  // Empty until the first pick, and while nothing may be picked.
  [[nodiscard]] const std::string& current() const {
    return current_;
  }

private:
  [[nodiscard]] double elapsed_seconds() const;
  std::optional<std::string> pick(SplitMix64& rng) const;
  void push_history(std::string_view next_id);
  PresetChange switch_to(std::string id);

  const PresetCatalog& catalog_;
  SchedulerConfig config_;
  SplitMix64 rng_;
  std::string current_;
  std::vector<std::string> history_;
  double now_seconds_ = 0.0;
  double last_switch_seconds_ = 0.0;
  std::optional<double> paused_elapsed_; // Time played when paused; empty while running.
  PlaybackPool pool_ = PlaybackPool::Everything;
  bool locked_ = false;
  bool skip_flashing_ = false;
};

} // namespace spectrae::core
