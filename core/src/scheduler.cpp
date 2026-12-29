#include "core/scheduler.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace spectrae::core {
namespace {

constexpr std::size_t kMaxHistory = 64;

} // namespace

Scheduler::Scheduler(const PresetCatalog& catalog, SchedulerConfig config, std::uint64_t seed)
    : catalog_(catalog), config_(config), rng_(seed) {}

std::optional<PresetChange> Scheduler::update(const FrameTime& time) {
  now_seconds_ = time.seconds;
  if (current_.empty()) {
    return next();
  }
  if (locked_ || paused() || elapsed_seconds() < config_.auto_advance_seconds) {
    return std::nullopt;
  }
  return next();
}

std::optional<PresetChange> Scheduler::next() {
  std::optional<std::string> id = pick(rng_);
  if (!id) {
    push_history({});
    current_.clear();
    return std::nullopt;
  }
  push_history(*id);
  return switch_to(std::move(*id));
}

std::optional<std::string> Scheduler::peek_next() const {
  SplitMix64 rng = rng_;
  return pick(rng);
}

std::optional<PresetChange> Scheduler::select_preset(std::string_view preset_id) {
  const PresetMetadata* preset = catalog_.find(preset_id);
  if (preset == nullptr || !is_eligible(*preset, config_.max_tier)) {
    return std::nullopt;
  }
  push_history(preset->id);
  return switch_to(preset->id);
}

std::optional<PresetChange> Scheduler::previous() {
  while (!history_.empty()) {
    std::string id = std::move(history_.back());
    history_.pop_back();
    const PresetMetadata* preset = catalog_.find(id);
    // Leaving out the presets in between can bring up the current one again.
    if (id != current_ && preset != nullptr && may_pick(*preset, PlaybackPool::Everything)) {
      return switch_to(std::move(id));
    }
  }
  return std::nullopt;
}

bool Scheduler::may_pick(const PresetMetadata& preset, PlaybackPool pool) const {
  return is_eligible(preset, config_.max_tier) && in_pool(preset, pool) &&
         !(skip_flashing_ && is_flashing(preset));
}

bool Scheduler::has_eligible_in(PlaybackPool pool) const {
  const std::vector<PresetMetadata>& presets = catalog_.presets();
  return std::any_of(presets.begin(), presets.end(),
                     [this, pool](const PresetMetadata& preset) { return may_pick(preset, pool); });
}

bool Scheduler::emptied_by_user() const {
  const std::vector<PresetMetadata>& presets = catalog_.presets();
  const bool any_works =
      std::any_of(presets.begin(), presets.end(), [this](const PresetMetadata& preset) {
        return preset.tier != PresetTier::Blocked && preset.tier <= config_.max_tier &&
               !preset.broken;
      });
  return any_works && !has_eligible_in(PlaybackPool::Everything);
}

void Scheduler::set_auto_advance_seconds(double seconds) {
  if (std::isfinite(seconds)) {
    config_.auto_advance_seconds =
        std::clamp(seconds, double{kMinAutoAdvanceSeconds}, double{kMaxAutoAdvanceSeconds});
  }
}

void Scheduler::set_paused(bool paused_now) {
  if (paused_now == paused()) {
    return;
  }
  if (paused_now) {
    paused_elapsed_ = elapsed_seconds();
  } else {
    last_switch_seconds_ = now_seconds_ - *paused_elapsed_;
    paused_elapsed_.reset();
  }
}

std::optional<double> Scheduler::seconds_until_next() const {
  if (locked_ || current_.empty()) {
    return std::nullopt;
  }
  return std::max(config_.auto_advance_seconds - elapsed_seconds(), 0.0);
}

double Scheduler::elapsed_seconds() const {
  return paused_elapsed_.value_or(now_seconds_ - last_switch_seconds_);
}

std::optional<std::string> Scheduler::pick(SplitMix64& rng) const {
  const PlaybackPool pool = has_eligible_in(pool_) ? pool_ : PlaybackPool::Everything;
  std::vector<const PresetMetadata*> candidates = catalog_.eligible_for_tier(config_.max_tier);
  std::erase_if(candidates, [&](const PresetMetadata* p) { return !may_pick(*p, pool); });
  if (candidates.size() > 1) {
    std::erase_if(candidates, [this](const PresetMetadata* p) { return p->id == current_; });
  }
  if (candidates.empty()) {
    return std::nullopt;
  }

  const auto weight = [this](const PresetMetadata* p) {
    return p->favorite ? std::max(config_.favorite_weight, 0.0F) : 1.0F;
  };
  float total = 0.0F;
  for (const PresetMetadata* candidate : candidates) {
    total += weight(candidate);
  }
  float target = rng.next_unit_float() * total;
  for (const PresetMetadata* candidate : candidates) {
    target -= weight(candidate);
    if (target < 0.0F) {
      return candidate->id;
    }
  }
  return candidates.back()->id; // Float rounding left a sliver past the last weight.
}

void Scheduler::push_history(std::string_view next_id) {
  if (!current_.empty() && next_id != current_) {
    history_.push_back(current_);
    if (history_.size() > kMaxHistory) {
      history_.erase(history_.begin());
    }
  }
}

PresetChange Scheduler::switch_to(std::string id) {
  current_ = std::move(id);
  last_switch_seconds_ = now_seconds_;
  if (paused()) {
    paused_elapsed_ = 0.0;
  }
  return PresetChange{current_, config_.transition_seconds};
}

} // namespace spectrae::core
