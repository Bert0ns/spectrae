#include "shell/motion_model.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <limits>

using namespace spectrae;

namespace {

constexpr auto kControls = ui::UiScreen::Controls;
constexpr auto kSettings = ui::UiScreen::Settings;
constexpr auto kLibrary = ui::UiScreen::Library;

} // namespace

TEST_CASE("motion model uses elapsed time and reverses from the current reveal", "[motion_model]") {
  shell::MotionModel motion;
  ui::UiState state;
  state.screen = kControls;
  state.message = ui::UiMessage::Liked;
  const auto panel = ui::panel_surface(kControls);
  const auto message = ui::message_surface(kControls);

  motion.project_to(state, false);
  CHECK(state.reveals[panel] == 0.05F);
  motion.advance(state, false, 0.11);
  motion.project_to(state, false);
  CHECK(state.reveals[panel] == 0.875F);
  CHECK(state.reveals[message] == 0.875F);

  state.message = ui::UiMessage::None;
  motion.advance(state, false, 0.0);
  motion.project_to(state, false);
  CHECK(state.reveals[message] == 0.875F);
  motion.advance(state, false, 0.11);
  motion.project_to(state, false);
  CHECK(state.reveals[panel] == 1.0F);
  CHECK(state.reveals[message] == 0.109375F);
}

TEST_CASE("motion model follows a finger and springs back from the release point",
          "[motion_model]") {
  const bool reduced_motion = GENERATE(false, true);
  shell::MotionModel motion;
  ui::UiState state;
  state.screen = kSettings;
  const auto panel = ui::panel_surface(kSettings);
  ui::LayoutResult layout;
  layout.input_mode = ui::InputMode::Touch;
  layout.draw_list.drawers[panel] = 400.0F;
  REQUIRE(motion.grab_drawer(state, layout));
  REQUIRE(motion.pull_drawer(160.0F));
  CHECK_FALSE(motion.pull_drawer(std::numeric_limits<float>::quiet_NaN()));
  motion.advance(state, reduced_motion, 0.22);
  motion.project_to(state, reduced_motion);
  CHECK(state.reveals[panel] == 0.6F);

  REQUIRE(motion.pull_drawer(500.0F));
  motion.project_to(state, reduced_motion);
  CHECK(state.reveals[panel] == 0.0F);
  REQUIRE(motion.pull_drawer(160.0F));
  motion.let_go_of_drawer(reduced_motion);
  CHECK_FALSE(motion.pull_drawer(200.0F));
  motion.advance(state, reduced_motion, 0.11);
  motion.project_to(state, reduced_motion);
  CHECK(state.reveals[panel] == (reduced_motion ? 1.0F : 0.95F));
  motion.drop_motion(state);
  motion.project_to(state, reduced_motion);
  CHECK(state.reveals[panel] == 1.0F);
}

TEST_CASE("motion model fades an outgoing drawer where it was pulled", "[motion_model]") {
  shell::MotionModel motion;
  ui::UiState state;
  state.screen = kSettings;
  const auto old_panel = ui::panel_surface(kSettings);
  const auto new_panel = ui::panel_surface(kLibrary);
  ui::LayoutResult layout;
  layout.input_mode = ui::InputMode::Touch;
  layout.draw_list.drawers[old_panel] = 400.0F;
  layout.draw_list.commands.emplace_back(
      ui::DrawRectCmd{.rect = {.y = 100.0F}, .clip_rect = std::nullopt, .surface = old_panel});
  REQUIRE(motion.grab_drawer(state, layout));
  REQUIRE(motion.pull_drawer(160.0F));
  motion.project_to(state, false);

  const float height = motion.prepare_screen_change(state, kLibrary, layout);
  CHECK(height == Catch::Approx(240.0F));
  REQUIRE(state.leaving[old_panel]);
  CHECK(std::get<ui::DrawRectCmd>(state.leaving[old_panel]->front()).rect.y ==
        Catch::Approx(260.0F));

  state.screen = kLibrary;
  motion.start_replacement(new_panel, 480.0F, height);
  motion.project_to(state, false);
  CHECK(state.reveals[new_panel] == Catch::Approx(0.5F));
  motion.advance(state, false, 0.22);
  motion.project_to(state, false);
  CHECK(state.reveals[new_panel] == 1.0F);
  CHECK_FALSE(state.leaving[old_panel]);
}

TEST_CASE("motion model takes the controls where they are and lets them go again",
          "[motion_model]") {
  shell::MotionModel motion;
  ui::UiState state;
  state.screen = ui::UiScreen::Controls;
  const auto panel = ui::panel_surface(ui::UiScreen::Controls);
  ui::LayoutResult layout;
  layout.draw_list.height = 1000;
  layout.draw_list.slide_distance = 40.0F;
  CHECK_FALSE(motion.grab_drawer(state, layout)); // Nothing a finger can pull.

  layout.drawer_rect = {.y = 600.0F, .w = 100.0F, .h = 380.0F};
  state.reveals[panel] = 0.5F; // Halfway in: drawn 20 px below its place.
  REQUIRE(motion.grab_drawer(state, layout));
  CHECK(state.controls_pulled);
  motion.project_to(state, false);
  CHECK(state.reveals[panel] == Catch::Approx(0.95F)); // Still 20 px, of 400.

  REQUIRE(motion.pull_drawer(80.0F));
  motion.let_go_of_drawer(false);
  motion.advance(state, false, 0.11);
  CHECK(state.controls_pulled); // Still on their way back.
  motion.advance(state, false, 0.22);
  CHECK_FALSE(state.controls_pulled);

  motion.project_to(state, false);
  REQUIRE(motion.grab_drawer(state, layout));
  motion.drop_motion(state);
  CHECK_FALSE(state.controls_pulled);
}
