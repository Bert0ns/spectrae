#include "shell/playback_projection.hpp"

#include "app/session.hpp"
#include "ports/i_clock.hpp"
#include "shell/host_support.hpp"

#include "contract/null_visualizer_engine.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <string>
#include <utility>
#include <vector>

using namespace spectrae;
using shell::PlaybackProjection;

namespace {

std::vector<core::PresetMetadata> test_presets() {
  return {
      {.id = "a", .name = "ALPHA", .path = "a.milk", .favorite = true, .author = "Ada"},
      {.id = "b", .name = "", .path = "b.milk", .tier = core::PresetTier::DesktopOnly},
      {.id = "blocked", .name = "", .path = "x.milk", .tier = core::PresetTier::Blocked},
      {.id = "h", .name = "HIDDEN", .path = "h.milk", .banned = true},
      {.id = "n", .name = "", .path = "native:n", .favorite = true, .built_in = true},
  };
}

struct Rig {
  contract::NullVisualizerEngine engine;
  shell::BuiltinPresetRepository repository;
  ports::FixedClock clock{1.0};
  app::Session session;
  app::Director& director = session.director();
  ui::UiState state;
  PlaybackProjection projection;

  explicit Rig(std::vector<core::PresetMetadata> presets = test_presets(),
               app::DirectorConfig config = {})
      : repository(std::move(presets)),
        session(clock, nullptr, &engine, &repository, nullptr, nullptr, std::move(config)) {}

  void project_playback(const core::UserSettings& settings = {}) {
    PlaybackProjection::project_playback(state, &session, settings);
  }

  [[nodiscard]] std::vector<std::string> listed() const {
    std::vector<std::string> ids;
    for (const ui::VisualItem& item : state.visuals) {
      ids.push_back(item.id);
    }
    return ids;
  }
};

} // namespace

TEST_CASE("projection shows the current visual, its countdown, and the counts", "[projection]") {
  Rig rig;
  REQUIRE(rig.director.select_preset("a"));
  rig.director.step_covered({.seconds = 5.0});
  rig.project_playback();

  CHECK(rig.state.visual_id == "a");
  CHECK(rig.state.title == "ALPHA");
  CHECK(rig.state.author == "Ada");
  CHECK(rig.state.liked);
  CHECK_FALSE(rig.state.locked);
  CHECK(rig.state.can_hide);
  CHECK(rig.state.seconds_left == 15);
  CHECK(rig.state.ring_progress == Catch::Approx(0.25F));
  CHECK(rig.state.pool == core::PlaybackPool::Everything);
  CHECK(rig.state.interval_seconds == 20);
  CHECK(rig.state.hidden_count == 1U);
  CHECK(rig.state.liked_count == 2U);
  CHECK(rig.state.exportable_count == 1U); // The built-in one has no file.

  // Without a name the id stands in, and Stay ends the countdown.
  REQUIRE(rig.director.select_preset("b"));
  rig.director.toggle_lock();
  rig.project_playback();
  CHECK(rig.state.title == "b");
  CHECK_FALSE(rig.state.liked);
  CHECK(rig.state.locked);
  CHECK_FALSE(rig.state.seconds_left);
  CHECK(rig.state.ring_progress == 0.0F);
}

TEST_CASE("projection without a session has no visual", "[projection]") {
  Rig rig;
  REQUIRE(rig.director.select_preset("a"));
  rig.director.toggle_lock();
  rig.state.screen = ui::UiScreen::Mood;
  rig.state.mood_thumbnails = {"calm.png", "flow.png", "wild.png"};
  rig.project_playback();

  core::UserSettings settings;
  settings.pool = core::PlaybackPool::Wild;
  settings.auto_advance_seconds = 60;
  PlaybackProjection::project_playback(rig.state, nullptr, settings);
  CHECK(rig.state.visual_id.empty());
  CHECK(rig.state.title.empty());
  CHECK(rig.state.author.empty());
  CHECK_FALSE(rig.state.liked);
  CHECK_FALSE(rig.state.locked);
  CHECK_FALSE(rig.state.can_hide);
  CHECK_FALSE(rig.state.seconds_left);
  CHECK(rig.state.pool == core::PlaybackPool::Wild);
  CHECK(rig.state.interval_seconds == 60);
  CHECK(rig.state.hidden_count == 0U);
  CHECK(rig.state.liked_count == 0U);
  CHECK(rig.state.exportable_count == 0U);
  CHECK(rig.state.mood_thumbnails == std::array<std::string, 3>{});
}

TEST_CASE("a hidden visual that still plays cannot be hidden again", "[projection]") {
  Rig rig({{.id = "n", .name = "", .path = "native:n", .banned = true}}, {.last_resort_id = "n"});
  rig.director.step({.seconds = 0.0}, {});
  rig.project_playback();
  CHECK(rig.state.visual_id == "n");
  CHECK_FALSE(rig.state.can_hide);
}

TEST_CASE("projection picks the mood pictures only for What plays next", "[projection]") {
  // Motion 0.01 is Calm, 0.03 Flow, 0.1 Wild.
  Rig rig({
      {.id = "c1", .name = "", .path = "1.milk", .avg_motion = 0.01F, .thumbnail = "calm-first"},
      {.id = "c2",
       .name = "x MASHUP (13)",
       .path = "2.milk",
       .avg_motion = 0.01F,
       .thumbnail = "calm-preferred",
       .flashes_per_second = 1.0F},
      {.id = "f1", .name = "", .path = "3.milk", .avg_motion = 0.03F},
      {.id = "f2",
       .name = "",
       .path = "4.milk",
       .avg_motion = 0.03F,
       .thumbnail = "flow-first",
       .flashes_per_second = 1.0F},
      {.id = "w1",
       .name = "",
       .path = "5.milk",
       .avg_motion = 0.1F,
       .thumbnail = "wild-flashing",
       .flashes_per_second = 9.0F},
  });
  rig.project_playback();
  CHECK(rig.state.mood_thumbnails == std::array<std::string, 3>{});

  rig.state.screen = ui::UiScreen::Mood;
  rig.project_playback();
  CHECK(rig.state.mood_thumbnails ==
        std::array<std::string, 3>{"calm-preferred", "flow-first", "wild-flashing"});

  rig.director.set_skip_flashing(true);
  rig.project_playback();
  CHECK(rig.state.mood_thumbnails ==
        std::array<std::string, 3>{"calm-preferred", "flow-first", ""});
}

TEST_CASE("projection lists the playable and the hidden visuals in catalog order", "[projection]") {
  Rig rig;
  rig.state.library_filter = ui::LibraryFilter::Liked;
  REQUIRE(rig.projection.project_library(rig.state, rig.director.catalog()));

  CHECK(rig.listed() == std::vector<std::string>{"a", "b", "h", "n"});
  CHECK(rig.state.visuals[0] ==
        ui::VisualItem{
            .id = "a", .title = "ALPHA", .author = "Ada", .liked = true, .flashing = true});
  CHECK(rig.state.visuals[1].title == "b");
  CHECK(rig.state.visuals[2].hidden);
  REQUIRE(rig.state.library_cache);
  CHECK(rig.state.library_cache->filtered_indices == std::vector<std::size_t>{0U, 3U});
  CHECK(rig.state.library_cache->counts.all == 3U);
  CHECK(rig.state.library_cache->counts.hidden == 1U);

  rig.state.library_filter = ui::LibraryFilter::Hidden;
  shell::filter_library(rig.state);
  CHECK(rig.state.library_cache->filtered_indices == std::vector<std::size_t>{2U});
}

TEST_CASE("projection rebuilds the list only after the catalog changed", "[projection]") {
  Rig rig;
  REQUIRE(rig.projection.project_library(rig.state, rig.director.catalog()));
  const std::uint64_t first = rig.projection.visuals_revision();
  const auto cache = rig.state.library_cache;
  CHECK_FALSE(rig.projection.project_library(rig.state, rig.director.catalog()));
  CHECK(rig.projection.visuals_revision() == first);
  CHECK(rig.state.library_cache == cache);

  // As many visuals as before, so the counts must not be taken from the old list.
  rig.session.library().set_favorite("b", true);
  CHECK(rig.projection.project_library(rig.state, rig.director.catalog()));
  CHECK(rig.projection.visuals_revision() > first);
  CHECK(rig.state.visuals[1].liked);
  CHECK(rig.state.library_cache->counts.liked == 3U);
}

TEST_CASE("projection forgets the lists of a session", "[projection]") {
  Rig rig;
  rig.projection.forget_visuals(rig.state);
  CHECK(rig.projection.visuals_revision() == 0U); // Nothing was listed.

  REQUIRE(rig.projection.project_library(rig.state, rig.director.catalog()));
  rig.state.mood_thumbnails = {"calm.png", "flow.png", "wild.png"};
  const std::uint64_t listed = rig.projection.visuals_revision();
  rig.projection.forget_visuals(rig.state);
  CHECK(rig.state.visuals.empty());
  CHECK_FALSE(rig.state.library_cache);
  CHECK(rig.state.mood_thumbnails == std::array<std::string, 3>{});
  CHECK(rig.projection.visuals_revision() > listed);

  // The next session may sit at the same address, with the same revision.
  CHECK(rig.projection.project_library(rig.state, rig.director.catalog()));
  CHECK(rig.listed().size() == 4U);
}
