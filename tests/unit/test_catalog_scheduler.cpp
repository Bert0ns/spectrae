#include "core/clock.hpp"
#include "core/preset_catalog.hpp"
#include "core/scheduler.hpp"

#include <catch2/catch_test_macros.hpp>

#include <initializer_list>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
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

core::PresetMetadata with_motion(const std::string& id, std::optional<float> motion) {
  core::PresetMetadata preset{id, id, id + ".milk", PresetTier::TvSafe};
  preset.avg_motion = motion;
  return preset;
}

// Two presets per mood; calm-1 and wild-1 are liked.
core::PresetCatalog make_mood_catalog() {
  core::PresetCatalog catalog;
  catalog.add(with_motion("calm-1", 0.005F));
  catalog.add(with_motion("calm-2", 0.010F));
  catalog.add(with_motion("flow-1", 0.030F));
  catalog.add(with_motion("flow-2", std::nullopt));
  catalog.add(with_motion("wild-1", 0.060F));
  catalog.add(with_motion("wild-2", 0.200F));
  catalog.set_favorite("calm-1", true);
  catalog.set_favorite("wild-1", true);
  return catalog;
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

TEST_CASE("split_preset_name separates author and title", "[core][catalog]") {
  const auto check = [](std::string_view raw, std::string_view author, std::string_view title) {
    const core::PresetName name = core::split_preset_name(raw);
    CHECK(name.author == author);
    CHECK(name.title == title);
  };
  check("Dbleja - Hovering Over Mars", "Dbleja", "Hovering Over Mars");
  check("$$$ Royal - Mashup (13)", "Royal", "Mashup (13)");
  check("suksma - Geiss - Cosmic Dust 2", "suksma", "Geiss - Cosmic Dust 2");
  check("phat + EoS - Bass_responce_Red", "phat + EoS", "Bass responce Red");
  check("LuX_-_Geiss - spacefurnace", "LuX - Geiss", "spacefurnace");
  check("Mig_Oscilloscope008", "", "Mig Oscilloscope008");
  check("Semi-detached", "", "Semi-detached");
  check("", "", "");
}

TEST_CASE("mood_of applies the motion limits", "[core][catalog]") {
  using core::Mood;
  const auto mood = [](std::optional<float> motion) {
    return core::mood_of(with_motion("x", motion));
  };
  CHECK(mood(0.0F) == Mood::Calm);
  CHECK(mood(0.0199F) == Mood::Calm);
  CHECK(mood(0.020F) == Mood::Flow);
  CHECK(mood(0.0449F) == Mood::Flow);
  CHECK(mood(0.045F) == Mood::Wild);
  CHECK(mood(1.0F) == Mood::Wild);
  CHECK(mood(std::nullopt) == Mood::Flow);
  CHECK(mood(std::numeric_limits<float>::quiet_NaN()) == Mood::Flow);
  CHECK(mood(std::numeric_limits<float>::infinity()) == Mood::Flow);
  CHECK(mood(-std::numeric_limits<float>::infinity()) == Mood::Flow);
}

TEST_CASE("PresetCatalog keeps broken presets apart from banned ones", "[core][catalog]") {
  core::PresetCatalog catalog = make_catalog();
  REQUIRE_FALSE(catalog.set_broken("missing", true));
  REQUIRE(catalog.set_broken("tv-b", true));
  REQUIRE_FALSE(catalog.find("tv-b")->banned);
  REQUIRE(catalog.set_banned("tv-b", false));
  REQUIRE(ids(catalog.eligible_for_tier(PresetTier::DesktopOnly)) ==
          std::vector<std::string>{"tv-a", "desk-c"});
}

// Recorded from the scheduler before pools existed.
TEST_CASE("Scheduler keeps its pick sequence with the default pool", "[core][scheduler]") {
  core::PresetCatalog catalog;
  for (const char* id : {"a", "b", "c", "d", "e", "f"}) {
    catalog.add({id, id, std::string(id) + ".milk", PresetTier::TvSafe});
  }
  catalog.set_favorite("b", true);
  catalog.set_banned("e", true);
  core::Scheduler scheduler(catalog, {.auto_advance_seconds = 10.0}, 2026);
  REQUIRE(scheduler.pool() == core::PlaybackPool::Everything);

  std::string picks;
  const auto record = [&picks](const std::optional<core::PresetChange>& change) {
    if (change) {
      picks += change->preset_id;
    }
  };
  for (int t = 0; t < 400; t += 5) {
    record(scheduler.update(at(t)));
    if (t % 35 == 0) {
      record(scheduler.next());
    }
    if (t % 85 == 80) {
      record(scheduler.previous());
    }
  }
  REQUIRE(picks == "fbdbfcfcbabafbcbabcbdbdbdabcbfdcdbcbdcadbfcfbcbcbdf");
}

TEST_CASE("Scheduler picks only inside each pool", "[core][scheduler][pool]") {
  using core::PlaybackPool;
  const core::PresetCatalog catalog = make_mood_catalog();
  const auto played = [&catalog](PlaybackPool pool) {
    core::Scheduler scheduler(catalog, {.auto_advance_seconds = 10.0}, 5);
    scheduler.set_pool(pool);
    REQUIRE(scheduler.pool() == pool);
    REQUIRE(scheduler.has_eligible_in(pool));
    std::set<std::string> seen;
    for (int i = 0; i < 100; ++i) {
      seen.insert(scheduler.update(at(i * 10.0))->preset_id);
      seen.insert(scheduler.next()->preset_id);
    }
    return seen;
  };
  CHECK(played(PlaybackPool::Everything).size() == 6);
  CHECK(played(PlaybackPool::Liked) == std::set<std::string>{"calm-1", "wild-1"});
  CHECK(played(PlaybackPool::Calm) == std::set<std::string>{"calm-1", "calm-2"});
  CHECK(played(PlaybackPool::Flow) == std::set<std::string>{"flow-1", "flow-2"});
  CHECK(played(PlaybackPool::Wild) == std::set<std::string>{"wild-1", "wild-2"});
}

TEST_CASE("Scheduler peek_next tells the next pick without changing it", "[core][scheduler]") {
  core::PresetCatalog catalog = make_mood_catalog();
  core::Scheduler peeked(catalog, {.auto_advance_seconds = 10.0}, 5);
  core::Scheduler plain(catalog, {.auto_advance_seconds = 10.0}, 5);
  for (int i = 0; i < 40; ++i) {
    if (i == 10) {
      peeked.set_pool(core::PlaybackPool::Liked);
      plain.set_pool(core::PlaybackPool::Liked);
    } else if (i == 20) {
      catalog.set_favorite("flow-1", true);
    } else if (i == 30) {
      REQUIRE(peeked.previous()->preset_id == plain.previous()->preset_id);
    }
    const std::optional<std::string> expected = peeked.peek_next();
    REQUIRE(peeked.peek_next() == expected);
    const std::optional<core::PresetChange> change =
        i % 2 == 0 ? peeked.update(at(i * 10.0)) : peeked.next();
    REQUIRE(change->preset_id == expected);
    REQUIRE((i % 2 == 0 ? plain.update(at(i * 10.0)) : plain.next())->preset_id == expected);
  }

  const core::PresetCatalog empty;
  CHECK_FALSE(core::Scheduler(empty, {}, 5).peek_next().has_value());
}

TEST_CASE("Scheduler falls back to every preset while its pool is empty",
          "[core][scheduler][pool]") {
  core::PresetCatalog catalog = make_mood_catalog();
  core::Scheduler scheduler(catalog, {}, 5);
  scheduler.set_pool(core::PlaybackPool::Calm);
  catalog.set_banned("calm-1", true);
  catalog.set_broken("calm-2", true);
  REQUIRE_FALSE(scheduler.has_eligible_in(core::PlaybackPool::Calm));

  std::set<std::string> seen;
  for (int i = 0; i < 100; ++i) {
    seen.insert(scheduler.next()->preset_id);
  }
  REQUIRE(seen == std::set<std::string>{"flow-1", "flow-2", "wild-1", "wild-2"});

  // The pool is still selected, so it applies again as soon as it has a preset.
  catalog.set_banned("calm-1", false);
  REQUIRE(scheduler.next()->preset_id == "calm-1");
}

TEST_CASE("Scheduler pool ignores presets above the device tier", "[core][scheduler][pool]") {
  core::PresetCatalog catalog = make_mood_catalog();
  core::PresetMetadata heavy = with_motion("heavy", 0.001F);
  heavy.tier = PresetTier::DesktopOnly;
  catalog.add(heavy);
  catalog.set_banned("calm-1", true);
  catalog.set_banned("calm-2", true);
  const core::Scheduler tv(catalog, {.max_tier = PresetTier::TvSafe}, 5);
  const core::Scheduler desktop(catalog, {.max_tier = PresetTier::DesktopOnly}, 5);
  REQUIRE_FALSE(tv.has_eligible_in(core::PlaybackPool::Calm));
  REQUIRE(desktop.has_eligible_in(core::PlaybackPool::Calm));
}

TEST_CASE("Scheduler select_preset and previous may leave the pool", "[core][scheduler][pool]") {
  const core::PresetCatalog catalog = make_mood_catalog();
  core::Scheduler scheduler(catalog, {.auto_advance_seconds = 10.0}, 5);
  scheduler.set_pool(core::PlaybackPool::Calm);
  scheduler.update(at(0.0));
  REQUIRE(scheduler.select_preset("wild-1")->preset_id == "wild-1");
  REQUIRE_FALSE(scheduler.update(at(9.0)).has_value());
  REQUIRE(scheduler.update(at(10.0))->preset_id.starts_with("calm-"));
  REQUIRE(scheduler.previous()->preset_id == "wild-1");
  REQUIRE(scheduler.next()->preset_id.starts_with("calm-"));
}

TEST_CASE("Scheduler reports the time left", "[core][scheduler][pace]") {
  const core::PresetCatalog catalog = make_catalog();
  core::Scheduler scheduler(catalog, {.auto_advance_seconds = 10.0}, 4);
  REQUIRE_FALSE(scheduler.seconds_until_next().has_value());
  scheduler.update(at(0.0));
  REQUIRE(scheduler.seconds_until_next() == 10.0);
  scheduler.update(at(4.0));
  REQUIRE(scheduler.seconds_until_next() == 6.0);

  scheduler.set_locked(true);
  REQUIRE_FALSE(scheduler.seconds_until_next().has_value());
  scheduler.update(at(25.0));
  scheduler.set_locked(false);
  REQUIRE(scheduler.seconds_until_next() == 0.0); // Overdue, never negative.

  scheduler.next();
  REQUIRE(scheduler.seconds_until_next() == 10.0);
}

TEST_CASE("Scheduler interval is clamped and ignores non-finite values",
          "[core][scheduler][pace]") {
  const core::PresetCatalog catalog = make_catalog();
  core::Scheduler scheduler(catalog, {}, 4);
  REQUIRE(scheduler.auto_advance_seconds() == 20.0);
  scheduler.set_auto_advance_seconds(60.0);
  REQUIRE(scheduler.auto_advance_seconds() == 60.0);
  for (const double bad :
       {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(),
        -std::numeric_limits<double>::infinity()}) {
    scheduler.set_auto_advance_seconds(bad);
    REQUIRE(scheduler.auto_advance_seconds() == 60.0);
  }
  scheduler.set_auto_advance_seconds(-1.0);
  REQUIRE(scheduler.auto_advance_seconds() == 5.0);
  scheduler.set_auto_advance_seconds(1e9);
  REQUIRE(scheduler.auto_advance_seconds() == 3600.0);
}

TEST_CASE("Scheduler interval change in mid-countdown keeps the time already played",
          "[core][scheduler][pace]") {
  const core::PresetCatalog catalog = make_catalog();
  core::Scheduler scheduler(catalog, {.auto_advance_seconds = 20.0}, 4);
  scheduler.update(at(0.0));
  scheduler.update(at(8.0));

  scheduler.set_auto_advance_seconds(60.0);
  REQUIRE(scheduler.seconds_until_next() == 52.0);
  REQUIRE_FALSE(scheduler.update(at(20.0)).has_value());

  scheduler.set_auto_advance_seconds(30.0);
  REQUIRE(scheduler.seconds_until_next() == 10.0);
  REQUIRE_FALSE(scheduler.update(at(29.0)).has_value());

  // Shorter than the time already played: the change is due on the next frame.
  scheduler.set_auto_advance_seconds(10.0);
  REQUIRE(scheduler.seconds_until_next() == 0.0);
  REQUIRE(scheduler.update(at(29.5)).has_value());
  REQUIRE(scheduler.seconds_until_next() == 10.0);
}

TEST_CASE("Scheduler pause freezes the time left without locking", "[core][scheduler][pace]") {
  const core::PresetCatalog catalog = make_catalog();
  core::Scheduler scheduler(catalog, {.auto_advance_seconds = 10.0}, 4);
  scheduler.update(at(0.0));
  scheduler.update(at(4.0));

  scheduler.set_paused(true);
  scheduler.set_paused(true); // Repeating it changes nothing.
  REQUIRE(scheduler.paused());
  REQUIRE_FALSE(scheduler.locked());
  for (double t = 5.0; t <= 100.0; t += 1.0) {
    REQUIRE_FALSE(scheduler.update(at(t)).has_value());
    REQUIRE(scheduler.seconds_until_next() == 6.0);
  }

  scheduler.set_paused(false);
  REQUIRE_FALSE(scheduler.paused());
  REQUIRE(scheduler.seconds_until_next() == 6.0);
  REQUIRE_FALSE(scheduler.update(at(105.0)).has_value());
  REQUIRE(scheduler.update(at(106.0)).has_value());

  // A manual change while paused restarts the countdown and stays paused.
  scheduler.update(at(109.0));
  scheduler.set_paused(true);
  REQUIRE(scheduler.next().has_value());
  REQUIRE_FALSE(scheduler.update(at(150.0)).has_value());
  REQUIRE(scheduler.seconds_until_next() == 10.0);
  scheduler.set_paused(false);
  REQUIRE_FALSE(scheduler.update(at(159.0)).has_value());
  REQUIRE(scheduler.update(at(160.0)).has_value());
}

TEST_CASE("Scheduler still makes its first pick while paused", "[core][scheduler][pace]") {
  const core::PresetCatalog catalog = make_catalog();
  core::Scheduler scheduler(catalog, {.auto_advance_seconds = 10.0}, 4);
  scheduler.set_paused(true);
  REQUIRE_FALSE(scheduler.seconds_until_next().has_value());
  REQUIRE(scheduler.update(at(3.0)).has_value());
  REQUIRE_FALSE(scheduler.update(at(50.0)).has_value());
  REQUIRE(scheduler.seconds_until_next() == 10.0);
}

core::PresetMetadata with_flashes(const std::string& id, float motion,
                                  std::optional<float> flashes) {
  core::PresetMetadata preset = with_motion(id, motion);
  preset.flashes_per_second = flashes;
  return preset;
}

TEST_CASE("is_flashing starts above three flashes per second", "[core][catalog][flashing]") {
  using Limits = std::numeric_limits<float>;
  CHECK_FALSE(core::is_flashing(with_flashes("a", 0.0F, 0.0F)));
  CHECK_FALSE(core::is_flashing(with_flashes("a", 0.0F, 3.0F)));
  CHECK(core::is_flashing(with_flashes("a", 0.0F, 3.5F)));
  CHECK(core::is_flashing(with_flashes("a", 0.0F, 4.0F)));
  // Never measured, or not a measurement.
  CHECK(core::is_flashing(with_flashes("a", 0.0F, std::nullopt)));
  CHECK(core::is_flashing(with_flashes("a", 0.0F, -1.0F)));
  CHECK(core::is_flashing(with_flashes("a", 0.0F, Limits::quiet_NaN())));
  CHECK(core::is_flashing(with_flashes("a", 0.0F, Limits::infinity())));
}

TEST_CASE("Scheduler leaves flashing presets out of every pool", "[core][scheduler][flashing]") {
  using core::PlaybackPool;
  core::PresetCatalog catalog;
  catalog.add(with_flashes("calm-steady", 0.01F, 0.0F));
  catalog.add(with_flashes("calm-strobe", 0.01F, 8.0F));
  catalog.add(with_flashes("wild-steady", 0.09F, 3.0F));
  catalog.add(with_flashes("wild-unknown", 0.09F, std::nullopt));
  catalog.add(with_flashes("flow-strobe", 0.03F, 4.0F));
  const auto played = [&catalog](PlaybackPool pool) {
    core::Scheduler scheduler(catalog, {.auto_advance_seconds = 10.0}, 5);
    scheduler.set_skip_flashing(true);
    scheduler.set_pool(pool);
    std::set<std::string> seen;
    for (int i = 0; i < 50; ++i) {
      seen.insert(scheduler.update(at(i * 10.0))->preset_id);
      seen.insert(scheduler.next()->preset_id);
    }
    return seen;
  };
  CHECK(played(PlaybackPool::Everything) == std::set<std::string>{"calm-steady", "wild-steady"});
  CHECK(played(PlaybackPool::Calm) == std::set<std::string>{"calm-steady"});
  CHECK(played(PlaybackPool::Wild) == std::set<std::string>{"wild-steady"});
  // The filter empties Flow, so it falls back to Everything.
  CHECK(played(PlaybackPool::Flow) == std::set<std::string>{"calm-steady", "wild-steady"});

  core::Scheduler scheduler(catalog, {}, 5);
  CHECK_FALSE(scheduler.skip_flashing());
  CHECK(scheduler.has_eligible_in(PlaybackPool::Flow));
  scheduler.set_skip_flashing(true);
  CHECK_FALSE(scheduler.has_eligible_in(PlaybackPool::Flow));
}

TEST_CASE("Scheduler previous skips flashing presets and select_preset plays them",
          "[core][scheduler][flashing]") {
  core::PresetCatalog catalog;
  catalog.add(with_flashes("steady-1", 0.03F, 0.0F));
  catalog.add(with_flashes("strobe", 0.03F, 9.0F));
  catalog.add(with_flashes("steady-2", 0.03F, 1.0F));
  core::Scheduler scheduler(catalog, {.auto_advance_seconds = 10.0}, 5);
  scheduler.set_skip_flashing(true);
  REQUIRE(scheduler.select_preset("steady-1"));
  REQUIRE(scheduler.select_preset("strobe")->preset_id == "strobe");
  REQUIRE(scheduler.select_preset("steady-2"));
  CHECK(scheduler.previous()->preset_id == "steady-1");

  REQUIRE(scheduler.select_preset("strobe"));
  CHECK(scheduler.update(at(10.0))->preset_id.starts_with("steady-"));
}

TEST_CASE("Scheduler stops while nothing may play and resumes when something may",
          "[core][scheduler][flashing]") {
  core::PresetCatalog catalog;
  catalog.add(with_flashes("strobe", 0.03F, 9.0F));
  core::Scheduler scheduler(catalog, {.auto_advance_seconds = 10.0}, 5);
  CHECK_FALSE(scheduler.emptied_by_user());
  scheduler.set_skip_flashing(true);
  CHECK(scheduler.emptied_by_user());
  CHECK_FALSE(scheduler.update(at(0.0)).has_value());

  // Picked by hand it plays until the next automatic change is due.
  REQUIRE(scheduler.select_preset("strobe"));
  CHECK_FALSE(scheduler.update(at(9.0)).has_value());
  CHECK(scheduler.current() == "strobe");
  CHECK_FALSE(scheduler.update(at(10.0)).has_value());
  CHECK(scheduler.current().empty());
  CHECK_FALSE(scheduler.seconds_until_next().has_value());

  scheduler.set_skip_flashing(false);
  CHECK_FALSE(scheduler.emptied_by_user());
  CHECK(scheduler.update(at(10.1))->preset_id == "strobe");

  // Hidden by the user counts, broken does not.
  catalog.set_banned("strobe", true);
  CHECK(scheduler.emptied_by_user());
  catalog.set_broken("strobe", true);
  CHECK_FALSE(scheduler.emptied_by_user());
}

} // namespace
} // namespace spectrae
