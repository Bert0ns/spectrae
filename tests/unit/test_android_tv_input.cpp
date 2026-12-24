#include "adapters/preset_manifest/combined_preset_repository.hpp"
#include "adapters/preset_manifest/preset_manifest_repository.hpp"
#include "app/session.hpp"
#include "hosts/android/tv_input.hpp"
#include "hosts/desktop/app_info.hpp"
#include "hosts/desktop/host_support.hpp"
#include "ports/i_clock.hpp"
#include "ui/layout.hpp"

#include "contract/null_visualizer_engine.hpp"

#include <catch2/catch_test_macros.hpp>

#include <deque>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace spectrae;
using hosts::android::fit_television;
using hosts::android::is_player_key;
using hosts::android::press_tv_key;
using hosts::android::remote_key;
using hosts::android::TvPress;
using hosts::desktop::DesktopController;
using hosts::desktop::HostRequest;
using hosts::desktop::Key;
using ui::UiScreen;

namespace {

// android.view.KeyEvent.KEYCODE_*, as a Fire TV remote sends them.
constexpr std::int32_t kBack = 4;
constexpr std::int32_t kUp = 19;
constexpr std::int32_t kDown = 20;
constexpr std::int32_t kLeft = 21;
constexpr std::int32_t kRight = 22;
constexpr std::int32_t kOk = 23;
constexpr std::int32_t kMenu = 82;
constexpr std::int32_t kPlayPause = 85;

std::optional<std::string> shipped_license(std::string_view name) {
  std::ifstream file(std::string(SPECTRAE_LICENSE_DIR) + "/" + std::string(name), std::ios::binary);
  if (!file) {
    return std::nullopt;
  }
  return std::string(std::istreambuf_iterator<char>(file), {});
}

std::unique_ptr<ports::IPresetRepository> shipped_presets() {
  return std::make_unique<adapters::preset_manifest::CombinedPresetRepository>(
      std::make_unique<adapters::preset_manifest::PresetManifestRepository>(
          SPECTRAE_PACK_MANIFEST, std::filesystem::path{}),
      std::filesystem::path{}, std::filesystem::path{},
      std::vector{hosts::desktop::spectrum_bars_preset()});
}

ui::Viewport fire_tv_stick() {
  // The density Android reports on a 1080p television is 2.
  return fit_television({.name = "android", .width = 1920, .height = 1080, .density_scale = 2.0F},
                        true);
}

// The app on a television with the bundled pack, set up as the Android host does it.
struct Tv {
  ports::FixedClock clock{1.0};
  contract::NullVisualizerEngine engine;
  std::unique_ptr<ports::IPresetRepository> repository = shipped_presets();
  app::Session session{clock, nullptr, &engine, repository.get()};
  DesktopController controller;

  explicit Tv(bool accepted = true) {
    session.start();
    session.tick({0, 1920, 1080});
    core::UserSettings settings;
    settings.photosensitivity_accepted = accepted;
    controller.set_settings(settings);
    controller.set_viewport(fire_tv_stick());
    controller.set_input_mode(ui::InputMode::DPad);
    controller.set_app_info(hosts::desktop::load_app_info(shipped_license));
    controller.bind_director(&session.director());
    controller.show_first_run_if_needed();
  }

  TvPress press(std::int32_t key, bool repeat = false) {
    return press_tv_key(controller, key, repeat);
  }
  [[nodiscard]] UiScreen screen() const {
    return controller.state().screen;
  }
  [[nodiscard]] std::string focus() const {
    return controller.layout().focused_id;
  }
  [[nodiscard]] std::string current_id() const {
    const core::PresetMetadata* preset = session.director().current_preset();
    return preset == nullptr ? std::string() : preset->id;
  }
};

// Where the four arrows lead from here, tried on copies of the controller.
struct Walk {
  std::map<std::string, DesktopController> at; // The controller with the focus on each id.
  std::set<std::string> offered;               // Every focusable widget any layout showed.

  explicit Walk(const DesktopController& start) {
    std::deque<std::string> open{start.layout().focused_id};
    at.emplace(open.front(), start);
    while (!open.empty()) {
      const DesktopController& from = at.at(open.front());
      open.pop_front();
      for (const ui::WidgetBox& widget : from.layout().widgets) {
        if (widget.visible && widget.focusable) {
          offered.insert(widget.id);
        }
      }
      for (const std::int32_t arrow : {kUp, kDown, kLeft, kRight}) {
        DesktopController next = from;
        (void)press_tv_key(next, arrow, false);
        const std::string id = next.layout().focused_id;
        if (at.try_emplace(id, std::move(next)).second) {
          open.push_back(id);
        }
      }
    }
  }

  [[nodiscard]] std::set<std::string> reached() const {
    std::set<std::string> ids;
    for (const auto& [id, controller] : at) {
      ids.insert(id);
    }
    return ids;
  }
};

// Every button the screen shows can take the focus by arrows alone, and `expected` are among them.
void check_walk(const Tv& tv, const std::set<std::string>& expected) {
  const Walk walk(tv.controller);
  const std::set<std::string> reached = walk.reached();
  for (const std::string& id : walk.offered) {
    INFO("shown but out of reach: " << id);
    CHECK(reached.contains(id));
  }
  for (const std::string& id : expected) {
    INFO("not reached: " << id);
    CHECK(reached.contains(id));
  }
}

// Arrows to `id`, then OK.
void choose(Tv& tv, const std::string& id) {
  const Walk walk(tv.controller);
  INFO("button=" << id);
  REQUIRE(walk.at.contains(id));
  tv.controller = walk.at.at(id);
  tv.press(kOk);
}

} // namespace

TEST_CASE("a television gets the TV layout, 720 dp high", "[android][tv]") {
  const ui::Viewport full_hd = fire_tv_stick();
  CHECK(full_hd.is_tv);
  CHECK(full_hd.density_scale == 1.5F); // 1920 x 1080 is 1280 x 720 dp.
  CHECK(
      fit_television({.width = 1280, .height = 720, .density_scale = 1.33F}, true).density_scale ==
      1.0F);

  // Phones, foldables, and tablets keep theirs.
  for (const ui::Viewport& other :
       {ui::mobile_viewport(), ui::landscape_phone_viewport(), ui::foldable_viewport()}) {
    const ui::Viewport kept = fit_television(other, false);
    CHECK_FALSE(kept.is_tv);
    CHECK(kept.density_scale == other.density_scale);
  }
}

TEST_CASE("the remote's and a gamepad's keys stand for controller keys", "[android][tv]") {
  const std::map<std::int32_t, Key> keys{
      {19, Key::Up},      {20, Key::Down},    {21, Key::Left},   {22, Key::Right},
      {23, Key::Enter},   {66, Key::Enter},   {160, Key::Enter}, {96, Key::Enter}, // A.
      {4, Key::Escape},   {111, Key::Escape}, {97, Key::Escape},                   // B.
      {109, Key::Escape}, {82, Key::S},       {108, Key::S}};                      // Start.
  for (const auto& [code, key] : keys) {
    INFO("key code=" << code);
    CHECK(remote_key(code) == key);
    CHECK_FALSE(is_player_key(code));
  }
  for (const std::int32_t code : {79, 85, 86, 87, 88, 89, 90, 126, 127}) {
    INFO("key code=" << code);
    CHECK(is_player_key(code));
    CHECK_FALSE(remote_key(code).has_value());
  }
  for (const std::int32_t code : {0, 3, 24, 25, 29, 91}) { // Home, volume, A, mute.
    INFO("key code=" << code);
    CHECK_FALSE(remote_key(code).has_value());
    CHECK_FALSE(is_player_key(code));
  }
}

TEST_CASE("the music keys go to the player and change nothing here", "[android][tv]") {
  Tv tv;
  const std::string playing = tv.current_id();
  for (const UiScreen screen : {UiScreen::None, UiScreen::Controls, UiScreen::Library}) {
    tv.controller.dispatch(ui::UiAction::OpenScreen, {.screen = screen});
    const std::string focus = tv.focus();
    const TvPress press = tv.press(kPlayPause);
    CHECK(press.player_key == kPlayPause);
    CHECK(press.request == HostRequest::None);
    CHECK_FALSE(tv.press(kPlayPause, true).player_key.has_value()); // Once per press.
    CHECK(tv.focus() == focus);
    CHECK(tv.current_id() == playing);
  }
}

TEST_CASE("a held key moves the focus, but never runs through visuals or presses twice",
          "[android][tv]") {
  Tv tv;
  const std::string first = tv.current_id();
  tv.press(kRight);
  const std::string second = tv.current_id();
  REQUIRE(second != first);
  tv.press(kRight, true);
  tv.press(kDown, true);
  CHECK(tv.current_id() == second);
  CHECK(tv.screen() == UiScreen::None);

  tv.press(kOk);
  REQUIRE(tv.focus() == "next");
  tv.press(kOk, true);
  CHECK(tv.current_id() == second);
  tv.press(kLeft, true); // Held arrows walk the buttons.
  CHECK(tv.focus() == "play_pause_lock");
  CHECK(tv.press(kBack, true).request == HostRequest::None);
  CHECK(tv.screen() == UiScreen::Controls);
  tv.press(kBack);
  CHECK(tv.press(kBack, true).request == HostRequest::None); // Held Back does not leave.
  CHECK(tv.press(kBack).request == HostRequest::Quit);
}

TEST_CASE("Menu opens and closes Settings, and does nothing over another sheet", "[android][tv]") {
  Tv tv;
  for (const UiScreen from : {UiScreen::None, UiScreen::Controls}) {
    tv.controller.dispatch(ui::UiAction::OpenScreen, {.screen = from});
    tv.press(kMenu);
    CHECK(tv.screen() == UiScreen::Settings);
    tv.press(kMenu);
    CHECK(tv.screen() == UiScreen::Controls);
  }
  for (const UiScreen sheet : {UiScreen::Library, UiScreen::Mood}) {
    tv.controller.dispatch(ui::UiAction::OpenScreen, {.screen = sheet});
    tv.press(kMenu);
    CHECK(tv.screen() == sheet);
    tv.press(kBack);
    CHECK(tv.screen() == UiScreen::Controls);
  }
}

TEST_CASE("every TV screen is walked with the D-pad, OK, and Back alone", "[android][tv]") {
  Tv tv(false);

  REQUIRE(tv.screen() == UiScreen::FirstRun);
  CHECK(tv.focus() == "allow_and_start");
  check_walk(tv, {"allow_and_start", "demo_beat", "skip_flashing"});
  CHECK(tv.press(kOk).request == HostRequest::RequestAudioPermission);
  REQUIRE(tv.screen() == UiScreen::None);
  CHECK(tv.controller.state().start_hint);

  tv.press(kOk);
  REQUIRE(tv.screen() == UiScreen::Controls);
  check_walk(tv, {"hide", "favorite", "presets_drawer", "prev", "play_pause_lock", "next", "more",
                  "mood"});

  choose(tv, "mood");
  REQUIRE(tv.screen() == UiScreen::Mood);
  check_walk(tv, {"close", "mood_calm", "mood_flow", "mood_wild", "pool_everything", "pool_liked",
                  "pace_10", "pace_20", "pace_60", "pace_300"});
  tv.press(kBack);
  REQUIRE(tv.screen() == UiScreen::Controls);

  choose(tv, "more");
  REQUIRE(tv.screen() == UiScreen::Settings);
  check_walk(tv, {"close", "settings_listening", "settings_bass_slider", "settings_mood",
                  "settings_skip_flashing", "settings_performance", "settings_keep_clean",
                  "settings_add_visuals", "frame_limit_none", "frame_limit_180", "frame_limit_120",
                  "frame_limit_60", "frame_limit_30", "settings_about"});

  choose(tv, "settings_listening");
  REQUIRE(tv.screen() == UiScreen::SoundSource);
  check_walk(tv, {"close"});
  tv.press(kBack);
  REQUIRE(tv.screen() == UiScreen::Settings);

  choose(tv, "settings_about");
  REQUIRE(tv.screen() == UiScreen::About);
  check_walk(tv, {"close", "about_source", "about_privacy", "about_license_0", "about_license_1",
                  "about_license_2"});

  choose(tv, "about_license_0");
  REQUIRE(tv.screen() == UiScreen::License);
  check_walk(tv, {"close"});
  for (int i = 0; i < 1000 && tv.controller.state().license_scroll_offset <
                                  tv.controller.layout().settings_scroll.max_scroll;
       ++i) {
    tv.press(kDown, true);
  }
  CHECK(tv.controller.state().license_scroll_offset ==
        tv.controller.layout().settings_scroll.max_scroll);
  for (const UiScreen back : {UiScreen::About, UiScreen::Settings, UiScreen::Controls}) {
    tv.press(kBack);
    REQUIRE(tv.screen() == back);
  }

  tv.press(kBack);
  REQUIRE(tv.screen() == UiScreen::None);
  tv.controller.set_no_sound_enabled(true);
  tv.controller.tick(10.5);
  REQUIRE(tv.screen() == UiScreen::NoSound);
  check_walk(tv, {"got_it"});
  tv.press(kBack);
  CHECK(tv.screen() == UiScreen::None);
}

TEST_CASE("No sound yet without the permission offers both buttons to the D-pad", "[android][tv]") {
  Tv tv;
  tv.controller.set_no_sound_enabled(true);
  tv.controller.set_audio_permission_granted(false);
  tv.controller.tick(10.5);
  REQUIRE(tv.screen() == UiScreen::NoSound);
  check_walk(tv, {"allow_access", "got_it"});
}

TEST_CASE("the D-pad reaches every visual of the bundled library and OK plays one",
          "[android][tv][library]") {
  Tv tv;
  tv.press(kDown);
  REQUIRE(tv.screen() == UiScreen::Library);
  const std::vector<ui::VisualItem>& visuals = tv.controller.state().visuals;
  REQUIRE(visuals.size() > 100U);

  const Walk walk(tv.controller);
  const std::vector<ui::TvRowItems> rows = ui::tv_rows(visuals, ui::LibraryFilter::All);
  std::set<std::string> reached;
  for (const auto& [id, controller] : walk.at) {
    const std::optional<ui::TvCardRef> card = ui::tv_card_ref(id);
    REQUIRE(card.has_value());
    const std::optional<std::size_t> index = ui::tv_card_visual(rows, *card);
    REQUIRE(index.has_value());
    reached.insert(visuals[*index].id);
  }
  CHECK(reached.size() == visuals.size());

  const std::string last = ui::tv_card_id(rows.back().row, rows.back().items.size() - 1U);
  choose(tv, last);
  CHECK(tv.current_id() == visuals[rows.back().items.back()].id);
  CHECK(tv.screen() == UiScreen::Controls);
}
