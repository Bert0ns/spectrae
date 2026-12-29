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

  motion.update_reveals(state, false);
  CHECK(state.reveals[panel] == 0.05F);
  motion.advance(state, false, 0.11);
  motion.update_reveals(state, false);
  CHECK(state.reveals[panel] == 0.875F);
  CHECK(state.reveals[message] == 0.875F);

  state.message = ui::UiMessage::None;
  motion.advance(state, false, 0.0);
  motion.update_reveals(state, false);
  CHECK(state.reveals[message] == 0.875F);
  motion.advance(state, false, 0.11);
  motion.update_reveals(state, false);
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
  motion.update_reveals(state, reduced_motion);
  CHECK(state.reveals[panel] == 0.6F);

  REQUIRE(motion.pull_drawer(500.0F));
  motion.update_reveals(state, reduced_motion);
  CHECK(state.reveals[panel] == 0.0F);
  REQUIRE(motion.pull_drawer(160.0F));
  motion.let_go_of_drawer(reduced_motion);
  CHECK_FALSE(motion.pull_drawer(200.0F));
  motion.advance(state, reduced_motion, 0.11);
  motion.update_reveals(state, reduced_motion);
  CHECK(state.reveals[panel] == (reduced_motion ? 1.0F : 0.95F));
  motion.drop_motion(state);
  motion.update_reveals(state, reduced_motion);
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
  motion.update_reveals(state, false);

  const float height = motion.prepare_screen_change(state, kLibrary, layout);
  CHECK(height == Catch::Approx(240.0F));
  REQUIRE(state.leaving[old_panel]);
  CHECK(std::get<ui::DrawRectCmd>(state.leaving[old_panel]->front()).rect.y ==
        Catch::Approx(260.0F));

  state.screen = kLibrary;
  motion.start_replacement(new_panel, 480.0F, height);
  motion.update_reveals(state, false);
  CHECK(state.reveals[new_panel] == Catch::Approx(0.5F));
  motion.advance(state, false, 0.22);
  motion.update_reveals(state, false);
  CHECK(state.reveals[new_panel] == 1.0F);
  CHECK_FALSE(state.leaving[old_panel]);
}
