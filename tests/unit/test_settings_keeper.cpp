#include "hosts/desktop/settings_keeper.hpp"

#include "app/director.hpp"
#include "contract/null_visualizer_engine.hpp"
#include "core/preset_catalog.hpp"
#include "core/user_settings.hpp"
#include "hosts/desktop/desktop_cli.hpp"
#include "hosts/desktop/host_support.hpp"
#include "ports/i_settings_store.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <future>
#include <memory>
#include <string>
#include <vector>

namespace spectrae {
namespace {

using core::UserSettings;
using hosts::desktop::SettingsKeeper;

// What the store saw. Read it only after flush(), which waits for the background save.
struct StoreLog {
  UserSettings stored;
  std::vector<UserSettings> saves;
  bool works = true;
  std::shared_future<void> gate; // When set, save() waits for it.
};

class FakeStore final : public ports::ISettingsStore {
public:
  explicit FakeStore(StoreLog& log) : log_(log) {}
  UserSettings load() override {
    return log_.stored;
  }
  bool save(const UserSettings& settings) override {
    if (log_.gate.valid()) {
      log_.gate.wait();
    }
    log_.saves.push_back(settings);
    return log_.works;
  }

private:
  StoreLog& log_;
};

UserSettings with_pace(int seconds) {
  UserSettings settings;
  settings.auto_advance_seconds = seconds;
  return settings;
}

TEST_CASE("settings keeper loads once and saves nothing without a change", "[desktop][settings]") {
  StoreLog log;
  log.stored = with_pace(60);
  {
    SettingsKeeper keeper(std::make_unique<FakeStore>(log));
    CHECK(keeper.settings() == with_pace(60));
    keeper.update(with_pace(60));
    keeper.tick(5.0);
    CHECK(keeper.flush());
  }
  CHECK(log.saves.empty());
}

TEST_CASE("settings keeper saves at most once per second", "[desktop][settings]") {
  StoreLog log;
  SettingsKeeper keeper(std::make_unique<FakeStore>(log));
  keeper.update(with_pace(10));
  keeper.tick(0.0); // The first change is saved at once.
  CHECK(keeper.flush());
  REQUIRE(log.saves.size() == 1U);

  for (int i = 0; i < 9; ++i) { // A slider being dragged.
    keeper.update(with_pace(100 + i));
    keeper.tick(0.1);
  }
  CHECK(log.saves.size() == 1U);
  keeper.tick(0.25);
  CHECK(keeper.flush());
  REQUIRE(log.saves.size() == 2U);
  CHECK(log.saves.back() == with_pace(108));
}

TEST_CASE("settings keeper never blocks a frame on slow storage", "[desktop][settings]") {
  StoreLog log;
  std::promise<void> release;
  log.gate = release.get_future().share();
  SettingsKeeper keeper(std::make_unique<FakeStore>(log));
  keeper.update(with_pace(10));
  keeper.tick(0.0);
  keeper.update(with_pace(30));
  keeper.tick(2.0); // Returns although the first save is still waiting.
  release.set_value();
  CHECK(keeper.flush());
  REQUIRE(log.saves.size() == 2U);
  CHECK(log.saves[0] == with_pace(10));
  CHECK(log.saves[1] == with_pace(30));
}

TEST_CASE("settings keeper saves pending changes on quit", "[desktop][settings]") {
  StoreLog log;
  {
    SettingsKeeper keeper(std::make_unique<FakeStore>(log));
    keeper.update(with_pace(10));
  }
  REQUIRE(log.saves.size() == 1U);
  CHECK(log.saves.front() == with_pace(10));
}

TEST_CASE("settings keeper retries a failed save on flush", "[desktop][settings]") {
  StoreLog log;
  log.works = false;
  SettingsKeeper keeper(std::make_unique<FakeStore>(log));
  keeper.update(with_pace(10));
  CHECK_FALSE(keeper.flush());
  CHECK(keeper.settings() == with_pace(10)); // Still in effect for this run.
  log.works = true;
  CHECK(keeper.flush());
  CHECK(keeper.flush());
  CHECK(log.saves.size() == 2U);
}

TEST_CASE("settings keeper works without a store", "[desktop][settings]") {
  SettingsKeeper keeper(nullptr);
  CHECK(keeper.settings() == UserSettings{});
  keeper.update(with_pace(10));
  keeper.tick(2.0);
  CHECK(keeper.flush());
  CHECK(keeper.settings() == with_pace(10));
}

TEST_CASE("stored pace, bass reaction, and pool apply before the first preset",
          "[desktop][settings]") {
  std::vector<core::PresetMetadata> presets(3);
  presets[0] = {.id = "calm", .name = "", .path = "calm", .avg_motion = 0.01F};
  presets[1] = {.id = "flow", .name = "", .path = "flow", .avg_motion = 0.03F};
  presets[2] = {.id = "wild", .name = "", .path = "wild", .avg_motion = 0.09F};
  hosts::desktop::BuiltinPresetRepository repository(presets);
  contract::NullVisualizerEngine engine;
  app::Director director(nullptr, &engine, &repository);

  UserSettings settings = with_pace(300);
  settings.pool = core::PlaybackPool::Wild;
  settings.bass_reaction_percent = 160;
  hosts::desktop::apply_settings(director, settings);
  CHECK(director.auto_advance_seconds() == 300.0);
  CHECK(director.bass_reaction_percent() == 160);
  director.step({0.0, 1.0 / 60.0, 0U}, {0U, 640U, 360U});
  REQUIRE(director.current_preset() != nullptr);
  CHECK(director.current_preset()->id == "wild");
  CHECK(director.presets_loaded() == 1U);

  settings.pool = core::PlaybackPool::Liked; // Nothing is liked.
  hosts::desktop::apply_settings(director, settings);
  CHECK(director.pool() == core::PlaybackPool::Wild);
}

TEST_CASE("the engine flag wins over the stored style", "[desktop][cli][settings]") {
  using hosts::desktop::EngineChoice;
  using hosts::desktop::startup_engine;
  hosts::desktop::DesktopCliOptions options;
  CHECK(startup_engine(options, core::VisualStyle::Milkdrop, true) == EngineChoice::Auto);
  CHECK(startup_engine(options, core::VisualStyle::Spectrum, true) == EngineChoice::Native);
  CHECK(startup_engine(options, core::VisualStyle::Spectrum, false) == EngineChoice::Auto);

  const std::vector<std::string_view> args{"--engine", "auto"};
  const auto parsed = hosts::desktop::parse_cli(args);
  REQUIRE(parsed.options.has_value());
  CHECK(startup_engine(*parsed.options, core::VisualStyle::Spectrum, true) == EngineChoice::Auto);
}

TEST_CASE("settings.json sits next to preferences.json", "[desktop][cli][settings]") {
  using hosts::desktop::preferences_path;
  using hosts::desktop::settings_path;
  hosts::desktop::DesktopCliOptions options;
  const std::filesystem::path manifest = std::filesystem::path("pack") / "manifest.json";
  CHECK(preferences_path(options, manifest) == std::filesystem::path("pack") / "preferences.json");
  CHECK(settings_path(options, manifest) == std::filesystem::path("pack") / "settings.json");
  CHECK(settings_path(options, "manifest.json") == std::filesystem::path("settings.json"));
  options.prefs = std::filesystem::path("home") / "likes.json";
  CHECK(settings_path(options, manifest) == std::filesystem::path("home") / "settings.json");
}

core::PresetMetadata measured(const std::string& id, float motion, float flashes) {
  return {.id = id, .name = "", .path = id, .avg_motion = motion, .flashes_per_second = flashes};
}

TEST_CASE("stored flashing filter applies before the first preset", "[desktop][settings]") {
  hosts::desktop::BuiltinPresetRepository repository(
      {measured("calm-strobe", 0.01F, 9.0F), measured("wild", 0.09F, 1.0F)});
  contract::NullVisualizerEngine engine;
  app::Director director(nullptr, &engine, &repository);

  UserSettings settings;
  settings.pool = core::PlaybackPool::Calm;
  settings.skip_flashing = true;
  hosts::desktop::apply_settings(director, settings);
  CHECK(director.pool() == core::PlaybackPool::Calm); // Kept for when the filter is turned off.
  director.step({0.0, 1.0 / 60.0, 0U}, {0U, 640U, 360U});
  CHECK(engine.loaded_presets() == std::vector<std::string>{"wild"});
}

TEST_CASE("Spectrum bars stands in while MilkDrop has nothing to play", "[desktop][settings]") {
  using hosts::desktop::SpectrumStandIn;
  using Switch = SpectrumStandIn::Switch;
  hosts::desktop::BuiltinPresetRepository repository({measured("strobe", 0.03F, 9.0F)});
  contract::NullVisualizerEngine engine;
  app::Director milkdrop(nullptr, &engine, &repository);
  const ports::RenderTarget target{0U, 640U, 360U};
  SpectrumStandIn stand_in;
  UserSettings settings;

  // Nothing to do while something plays, also before the first pick.
  CHECK(stand_in.update(&milkdrop, true, settings) == Switch::None);
  milkdrop.step({0.0, 1.0 / 60.0, 0U}, target);
  CHECK(stand_in.update(&milkdrop, true, settings) == Switch::None);

  // The setting takes effect on the next frame, in both directions.
  settings.skip_flashing = true;
  CHECK(stand_in.update(&milkdrop, true, settings) == Switch::ToSpectrum);
  CHECK(stand_in.update(&milkdrop, false, settings) == Switch::None);
  settings.skip_flashing = false;
  CHECK(stand_in.update(&milkdrop, false, settings) == Switch::ToMilkdrop);
  milkdrop.step({0.1, 1.0 / 60.0, 6U}, target);
  CHECK(milkdrop.current_preset() != nullptr);
  CHECK(stand_in.update(&milkdrop, true, settings) == Switch::None);

  // Spectrum bars as the user's own choice stays, whatever the filter does.
  settings.skip_flashing = true;
  CHECK(stand_in.update(&milkdrop, false, settings) == Switch::None);
  settings.skip_flashing = false;
  CHECK(stand_in.update(&milkdrop, false, settings) == Switch::None);

  // So does a machine without MilkDrop.
  CHECK(stand_in.update(nullptr, false, settings) == Switch::None);
}

TEST_CASE("the flashing filter never empties Spectrum bars", "[desktop][settings]") {
  hosts::desktop::BuiltinPresetRepository repository(hosts::desktop::native_builtin_presets());
  contract::NullVisualizerEngine engine;
  app::Director director(nullptr, &engine, &repository);
  UserSettings settings;
  settings.skip_flashing = true;
  hosts::desktop::apply_settings(director, settings);
  director.step({0.0, 1.0 / 60.0, 0U}, {0U, 640U, 360U});
  CHECK(director.current_preset() != nullptr);
}

} // namespace
} // namespace spectrae
