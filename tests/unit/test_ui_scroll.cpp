#include "ui/scroll.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <limits>

using namespace spectrae;

TEST_CASE("clamp_scroll keeps an offset within the list", "[ui][scroll]") {
  CHECK(ui::clamp_scroll(-1.0F, 100.0F) == 0.0F);
  CHECK(ui::clamp_scroll(40.0F, 100.0F) == 40.0F);
  CHECK(ui::clamp_scroll(140.0F, 100.0F) == 100.0F);
  CHECK(ui::clamp_scroll(40.0F, -5.0F) == 0.0F); // The list is shorter than its view.
  CHECK(ui::clamp_scroll(std::numeric_limits<float>::quiet_NaN(), 100.0F) == 0.0F);
  CHECK(ui::clamp_scroll(std::numeric_limits<float>::infinity(), 100.0F) == 0.0F);
}

TEST_CASE("reveal_scroll moves no further than the item needs", "[ui][scroll]") {
  // The view shows 200 to 500 of a list that scrolls up to 1000.
  const auto [item, expected] = GENERATE(table<ui::ScrollSpan, float>({
      {{250.0F, 350.0F}, 200.0F},
      {{200.0F, 500.0F}, 200.0F},
      {{150.0F, 250.0F}, 150.0F},
      {{450.0F, 550.0F}, 250.0F},
      {{-50.0F, 50.0F}, 0.0F},
      {{1900.0F, 2000.0F}, 1000.0F},
      {{250.0F, 700.0F}, 250.0F}, // Longer than the view: its start shows.
  }));
  CHECK(ui::reveal_scroll(200.0F, 1000.0F, item, {200.0F, 500.0F}) == expected);
}
