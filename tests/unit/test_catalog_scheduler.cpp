#include "core/clock.hpp"
#include "core/preset_catalog.hpp"
#include "core/scheduler.hpp"

#include <catch2/catch_test_macros.hpp>

#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace spectrae {
namespace {

using core::PresetTier;

core::PresetCatalog make_catalog() {
  core::PresetCatalog catalog;
  catalog.add({"tv-a", "TV A", "a.milk", PresetTier::TvSafe});
  catalog.add({"tv-b", "TV B", "b.milk", PresetTier::TvSafe});
  catalog.add({"desk-c", "Desk C", "c.milk", PresetTier::DesktopOnly});
  catalog.add({"blocked-d", "Blocked D", "d.milk", PresetTier::Blocked});
  return catalog;
}

std::vector<std::string> ids(const std::vector<const core::PresetMetadata*>& presets) {
  std::vector<std::string> out;
  for (const core::PresetMetadata* preset : presets) {
    out.push_back(preset->id);
  }
  return out;
}

core::FrameTime at(double seconds) {
  return {seconds, 1.0 / 60.0, static_cast<std::uint64_t>(seconds * 60.0)};
}

TEST_CASE("PresetCatalog adds, finds, and rejects duplicate ids", "[core][catalog]") {
  core::PresetCatalog catalog = make_catalog();
  REQUIRE(catalog.size() == 4);
  REQUIRE_FALSE(catalog.add({"tv-a", "Other", "x.milk", PresetTier::DesktopOnly}));
  REQUIRE(catalog.find("tv-a")->name == "TV A");
  REQUIRE(catalog.find("missing") == nullptr);
  REQUIRE_FALSE(catalog.set_favorite("missing", true));
  REQUIRE_FALSE(catalog.set_banned("missing", true));
}

TEST_CASE("PresetCatalog filters by tier and excludes blocked presets", "[core][catalog]") {
  const core::PresetCatalog catalog = make_catalog();
  REQUIRE(ids(catalog.eligible_for_tier(PresetTier::TvSafe)) ==
          std::vector<std::string>{"tv-a", "tv-b"});
  REQUIRE(ids(catalog.eligible_for_tier(PresetTier::DesktopOnly)) ==
          std::vector<std::string>{"tv-a", "tv-b", "desk-c"});
  REQUIRE(ids(catalog.eligible_for_tier(PresetTier::Blocked)) ==
          std::vector<std::string>{"tv-a", "tv-b", "desk-c"});
}

TEST_CASE("PresetCatalog excludes banned presets", "[core][catalog]") {
  core::PresetCatalog catalog = make_catalog();
  REQUIRE(catalog.set_banned("tv-b", true));
  REQUIRE(ids(catalog.eligible_for_tier(PresetTier::DesktopOnly)) ==
          std::vector<std::string>{"tv-a", "desk-c"});
  REQUIRE(catalog.set_banned("tv-b", false));
  REQUIRE(catalog.eligible_for_tier(PresetTier::DesktopOnly).size() == 3);
}

TEST_CASE("Scheduler picks on the first frame and auto-advances on its timer",
          "[core][scheduler]") {
  const core::PresetCatalog catalog = make_catalog();
  core::Scheduler scheduler(catalog, {.auto_advance_seconds = 10.0, .transition_seconds = 2.0}, 1);

  const std::optional<core::PresetChange> first = scheduler.update(at(0.0));
  REQUIRE(first.has_value());
  REQUIRE(first->transition_seconds == 2.0);
  REQUIRE(scheduler.current() == first->preset_id);

  REQUIRE_FALSE(scheduler.update(at(5.0)).has_value());
  REQUIRE_FALSE(scheduler.update(at(9.99)).has_value());
  const std::optional<core::PresetChange> second = scheduler.update(at(10.0));
  REQUIRE(second.has_value());
  REQUIRE(second->preset_id != first->preset_id);
  REQUIRE_FALSE(scheduler.update(at(19.0)).has_value());
  REQUIRE(scheduler.update(at(20.0)).has_value());
}

TEST_CASE("Scheduler never repeats the current preset when another is eligible",
          "[core][scheduler]") {
  core::PresetCatalog catalog;
  catalog.add({"one", "One", "1.milk", PresetTier::TvSafe});
  catalog.add({"two", "Two", "2.milk", PresetTier::TvSafe});
  core::Scheduler scheduler(catalog, {}, 3);
  std::string previous = scheduler.next()->preset_id;
  for (int i = 0; i < 100; ++i) {
    const std::string current = scheduler.next()->preset_id;
    REQUIRE(current != previous);
    previous = current;
  }
}

TEST_CASE("Scheduler repeats the only eligible preset and handles an empty catalog",
          "[core][scheduler]") {
  core::PresetCatalog catalog;
  core::Scheduler scheduler(catalog, {}, 3);
  REQUIRE_FALSE(scheduler.update(at(0.0)).has_value());
  REQUIRE(scheduler.current().empty());

  catalog.add({"solo", "Solo", "s.milk", PresetTier::TvSafe});
  REQUIRE(scheduler.next()->preset_id == "solo");
  REQUIRE(scheduler.next()->preset_id == "solo");
}

TEST_CASE("Scheduler respects tier and bans", "[core][scheduler]") {
  core::PresetCatalog catalog = make_catalog();
  catalog.set_banned("tv-a", true);
  core::Scheduler scheduler(catalog, {.max_tier = PresetTier::TvSafe}, 9);
  for (int i = 0; i < 20; ++i) {
    REQUIRE(scheduler.next()->preset_id == "tv-b");
  }
}

TEST_CASE("Scheduler weights favorites deterministically", "[core][scheduler]") {
  core::PresetCatalog catalog;
  for (const char* id : {"a", "b", "c", "d"}) {
    catalog.add({id, id, std::string(id) + ".milk", PresetTier::TvSafe});
  }
  catalog.set_favorite("a", true);

  const auto draw = [&catalog](std::uint64_t seed) {
    core::Scheduler scheduler(catalog, {.favorite_weight = 3.0F}, seed);
    std::map<std::string, int> counts;
    std::vector<std::string> order;
    for (int i = 0; i < 6000; ++i) {
      order.push_back(scheduler.next()->preset_id);
      ++counts[order.back()];
    }
    return std::make_pair(counts, order);
  };

  const auto [counts, order] = draw(2024);
  // Excluding the current preset, "a" wins 3/5 of draws while it is not playing and never
  // while it is. Its long-run share settles at 3/8 versus 5/24 for each other preset.
  REQUIRE(counts.at("a") > 2000);
  for (const char* other : {"b", "c", "d"}) {
    REQUIRE(counts.at(other) > 1000);
    REQUIRE(counts.at(other) < 1500);
    REQUIRE(counts.at("a") > counts.at(other) * 3 / 2);
  }

  // Same seed and catalog, same sequence of picks.
  REQUIRE(draw(2024).second == order);
  REQUIRE(draw(2025).second != order);
}

TEST_CASE("Scheduler lock stops auto-advance but not manual skips", "[core][scheduler]") {
  const core::PresetCatalog catalog = make_catalog();
  core::Scheduler scheduler(catalog, {.auto_advance_seconds = 1.0}, 4);
  const std::string first = scheduler.update(at(0.0))->preset_id;

  scheduler.set_locked(true);
  REQUIRE(scheduler.locked());
  for (double t = 1.0; t < 100.0; t += 1.0) {
    REQUIRE_FALSE(scheduler.update(at(t)).has_value());
  }
  REQUIRE(scheduler.current() == first);
  REQUIRE(scheduler.next().has_value());
  REQUIRE(scheduler.current() != first);

  scheduler.set_locked(false);
  REQUIRE(scheduler.update(at(101.0)).has_value());
}

TEST_CASE("Scheduler manual next restarts the auto-advance timer", "[core][scheduler]") {
  const core::PresetCatalog catalog = make_catalog();
  core::Scheduler scheduler(catalog, {.auto_advance_seconds = 10.0}, 4);
  scheduler.update(at(0.0));
  scheduler.update(at(8.0));
  REQUIRE(scheduler.next().has_value());
  REQUIRE_FALSE(scheduler.update(at(12.0)).has_value());
  REQUIRE(scheduler.update(at(18.0)).has_value());
}

TEST_CASE("Scheduler previous walks back through history", "[core][scheduler]") {
  core::PresetCatalog catalog = make_catalog();
  core::Scheduler scheduler(catalog, {}, 8);
  REQUIRE_FALSE(scheduler.previous().has_value());

  std::vector<std::string> played;
  for (int i = 0; i < 4; ++i) {
    played.push_back(scheduler.next()->preset_id);
  }
  REQUIRE(scheduler.previous()->preset_id == played[2]);
  REQUIRE(scheduler.previous()->preset_id == played[1]);

  // A preset banned since it played is skipped.
  catalog.set_banned(played[0], true);
  REQUIRE_FALSE(scheduler.previous().has_value());
  REQUIRE(scheduler.current() == played[1]);
}

TEST_CASE("Scheduler does not stack duplicates of the only preset in history",
          "[core][scheduler]") {
  core::PresetCatalog catalog;
  catalog.add({"solo", "Solo", "s.milk", PresetTier::TvSafe});
  core::Scheduler scheduler(catalog, {}, 3);
  for (int i = 0; i < 5; ++i) {
    REQUIRE(scheduler.next()->preset_id == "solo");
  }
  REQUIRE_FALSE(scheduler.previous().has_value());
}

TEST_CASE("Scheduler treats a negative favorite weight as zero", "[core][scheduler]") {
  core::PresetCatalog catalog;
  core::PresetMetadata fav{"fav", "Fav", "f.milk", PresetTier::TvSafe};
  fav.favorite = true;
  catalog.add(fav);
  catalog.add({"plain", "Plain", "p.milk", PresetTier::TvSafe});
  core::SchedulerConfig config;
  config.favorite_weight = -5.0F;
  for (std::uint64_t seed = 0; seed < 20; ++seed) {
    core::Scheduler scheduler(catalog, config, seed);
    REQUIRE(scheduler.next()->preset_id ==
            "plain"); // The favorite has zero weight on a first pick.
  }
}

TEST_CASE("Scheduler select_preset jumps to an eligible preset, updates history, and resets timer",
          "[core][scheduler]") {
  core::PresetCatalog catalog = make_catalog();
  core::Scheduler scheduler(
      catalog,
      {.auto_advance_seconds = 10.0, .transition_seconds = 2.5, .max_tier = PresetTier::TvSafe}, 7);
  REQUIRE(scheduler.update(at(0.0)).has_value());
  const std::string first = scheduler.current();
  const std::string other = (first == "tv-a") ? "tv-b" : "tv-a";

  // Rejects unknown, blocked, out-of-tier, and banned presets without mutating state.
  REQUIRE_FALSE(scheduler.select_preset("missing").has_value());
  REQUIRE_FALSE(scheduler.select_preset("blocked-d").has_value());
  REQUIRE_FALSE(scheduler.select_preset("desk-c").has_value());
  catalog.set_banned(other, true);
  REQUIRE_FALSE(scheduler.select_preset(other).has_value());
  REQUIRE(scheduler.current() == first);
  catalog.set_banned(other, false);

  // Advances time close to auto-advance, locks, and jumps directly to `other`.
  REQUIRE_FALSE(scheduler.update(at(8.0)).has_value());
  scheduler.set_locked(true);
  const std::optional<core::PresetChange> jumped = scheduler.select_preset(other);
  REQUIRE(jumped.has_value());
  REQUIRE(jumped->preset_id == other);
  REQUIRE(jumped->transition_seconds == 2.5);
  REQUIRE(scheduler.current() == other);

  // Re-selecting the current preset does not duplicate history.
  REQUIRE(scheduler.select_preset(other).has_value());
  REQUIRE(scheduler.previous()->preset_id == first);
  REQUIRE_FALSE(scheduler.previous().has_value());

  // Selecting restarted the auto-advance timer from t=8.0.
  scheduler.set_locked(false);
  REQUIRE_FALSE(scheduler.update(at(17.0)).has_value());
  REQUIRE(scheduler.update(at(18.0)).has_value());
}

} // namespace
} // namespace spectrae
