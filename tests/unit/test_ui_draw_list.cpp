#include "ui/draw_list.hpp"
#include "ui/i_image_provider.hpp"
#include "ui/software_raster.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <numbers>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace spectrae {
namespace {

using Catch::Approx;
using ui::ColorRgba;
using ui::DrawArcCmd;
using ui::DrawCmd;
using ui::DrawIconCmd;
using ui::DrawImageCmd;
using ui::DrawInputs;
using ui::DrawList;
using ui::DrawRectCmd;
using ui::DrawTextCmd;
using ui::IconId;
using ui::Rect;
using ui::RgbaImage;

constexpr ColorRgba kWhite{255, 255, 255, 255};
constexpr ColorRgba kRed{255, 0, 0, 255};
constexpr ColorRgba kGreen{0, 255, 0, 255};
constexpr ColorRgba kBlue{0, 0, 255, 255};
constexpr ColorRgba kNone{0, 0, 0, 0};
constexpr float kInf = std::numeric_limits<float>::infinity();
constexpr float kNan = std::numeric_limits<float>::quiet_NaN();

class MapImages final : public ui::IImageProvider {
public:
  std::map<std::string, RgbaImage, std::less<>> images;

  const RgbaImage* find_image(std::string_view key) override {
    const auto it = images.find(key);
    return it != images.end() ? &it->second : nullptr;
  }
};

ColorRgba pixel(const RgbaImage& img, std::uint32_t x, std::uint32_t y) {
  const std::size_t i = (std::size_t{y} * img.width + x) * 4U;
  return {img.rgba[i], img.rgba[i + 1], img.rgba[i + 2], img.rgba[i + 3]};
}

bool same(ColorRgba a, ColorRgba b) {
  return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
}

// Sum of alpha in units of one solid pixel.
double ink(const RgbaImage& img) {
  double total = 0.0;
  for (std::size_t i = 3; i < img.rgba.size(); i += 4U) {
    total += img.rgba[i];
  }
  return total / 255.0;
}

RgbaImage draw(std::vector<DrawCmd> commands, std::uint32_t size = 40, float scale = 1.0F,
               const DrawInputs& inputs = {}, ColorRgba background = kNone) {
  const DrawList list{.width = size, .height = size, .commands = std::move(commands)};
  const auto pixels = static_cast<std::uint32_t>(std::lround(static_cast<float>(size) * scale));
  RgbaImage img = ui::make_solid_image(pixels, pixels, background);
  ui::rasterize_draw_list(img, list, scale, scale, inputs);
  return img;
}

DrawInputs progress(float value, ui::IImageProvider* images = nullptr) {
  return {.images = images, .animation = {.change_progress = value}};
}

// 8x4: a red and a blue quarter at the ends, a green and a white one between them, and a dark last
// row, so cropping, mirroring, and turning all show.
RgbaImage test_picture() {
  RgbaImage img = ui::make_solid_image(8, 4, kWhite);
  constexpr std::array<ColorRgba, 4> kColumns{kRed, kGreen, kWhite, kBlue};
  for (std::uint32_t y = 0; y < 4; ++y) {
    for (std::uint32_t x = 0; x < 8; ++x) {
      const ColorRgba c = y == 3U ? ColorRgba{20, 20, 20, 255} : kColumns[x / 2U];
      const std::size_t i = (std::size_t{y} * 8U + x) * 4U;
      img.rgba[i] = c.r;
      img.rgba[i + 1] = c.g;
      img.rgba[i + 2] = c.b;
    }
  }
  return img;
}

// Golden images -----------------------------------------------------------------------------------

constexpr std::uint32_t kGoldenSize = 20; // Viewport pixels at 1x.

struct GoldenScene {
  std::string name;
  std::vector<DrawCmd> commands;
};

std::vector<GoldenScene> golden_scenes() {
  const ui::UiTheme theme;
  const DrawRectCmd rect{.rect = {2.0F, 3.0F, 16.0F, 13.0F},
                         .fill_rgba = theme.pane,
                         .border_rgba = theme.accent,
                         .border_width = 1.5F,
                         .corner_radius = 5.0F};
  const DrawTextCmd text{.text = "Ag", .x = 1.0F, .y = 0.0F, .color_rgba = theme.ink};
  const DrawIconCmd icon{
      .icon = IconId::Heart, .rect = {1.0F, 1.0F, 18.0F, 18.0F}, .tint_rgba = theme.accent_text};
  const DrawIconCmd logo{.icon = IconId::Logo, .rect = {0.0F, 0.0F, 20.0F, 20.0F}};
  const DrawImageCmd image{
      .key = "picture", .rect = {2.0F, 2.0F, 16.0F, 12.0F}, .corner_radius = 4.0F};
  DrawImageCmd missing = image;
  missing.key = "missing";
  const DrawArcCmd arc{.center_x = 10.0F,
                       .center_y = 10.0F,
                       .radius = 7.0F,
                       .stroke_width = 3.0F,
                       .color_rgba = theme.accent};

  std::vector<GoldenScene> scenes{{"rect", {rect}},   {"text", {text}},
                                  {"icon", {icon}},   {"logo", {logo}},
                                  {"image", {image}}, {"image_missing", {missing}},
                                  {"arc", {arc}}};
  // Each kind covers part of the one before it.
  scenes.push_back({"overlap",
                    {image, text,
                     DrawRectCmd{.rect = {7.0F, 5.0F, 13.0F, 12.0F},
                                 .fill_rgba = theme.solid,
                                 .border_rgba = kNone,
                                 .corner_radius = 4.0F},
                     icon, arc}});
  GoldenScene clipped{"clip", scenes.back().commands};
  for (DrawCmd& command : clipped.commands) {
    std::visit([](auto& cmd) { cmd.clip_rect = Rect{4.0F, 6.0F, 11.0F, 8.0F}; }, command);
  }
  scenes.push_back(std::move(clipped));
  return scenes;
}

void write_ppm(const std::filesystem::path& path, const RgbaImage& img) {
  std::filesystem::create_directories(path.parent_path());
  std::ofstream out(path, std::ios::binary);
  out << "P6\n" << img.width << ' ' << img.height << "\n255\n";
  for (std::size_t i = 0; i < img.rgba.size(); i += 4U) {
    out.write(reinterpret_cast<const char*>(&img.rgba[i]), 3);
  }
  REQUIRE(out.good());
}

RgbaImage read_ppm(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  std::string magic;
  RgbaImage img;
  int max_value = 0;
  in >> magic >> img.width >> img.height >> max_value;
  in.get();
  REQUIRE(in.good());
  REQUIRE(magic == "P6");
  REQUIRE(img.width <= 1024U);
  REQUIRE(img.height <= 1024U);
  img.rgba.assign(std::size_t{img.width} * img.height * 4U, 255U);
  for (std::size_t i = 0; i < img.rgba.size(); i += 4U) {
    in.read(reinterpret_cast<char*>(&img.rgba[i]), 3);
  }
  REQUIRE(in.good());
  return img;
}

// SPECTRAE_UPDATE_GOLDENS=1 rewrites the images in tests/golden/ui instead of comparing.
TEST_CASE("Draw commands match their golden images at 1x, 1.5x, and 3x", "[ui][raster][golden]") {
  const bool update = std::getenv("SPECTRAE_UPDATE_GOLDENS") != nullptr;
  constexpr int kTolerance = 3; // Per channel, for compilers that round floats differently.
  constexpr std::array<std::pair<float, const char*>, 3> kScales{
      {{1.0F, "1x"}, {1.5F, "1.5x"}, {3.0F, "3x"}}};
  MapImages images;
  images.images["picture"] = test_picture();

  for (const GoldenScene& scene : golden_scenes()) {
    for (const auto& [scale, suffix] : kScales) {
      const std::string name = scene.name + "_" + suffix + ".ppm";
      INFO(name);
      const RgbaImage actual =
          draw(scene.commands, kGoldenSize, scale, progress(0.3F, &images), {60, 110, 80, 255});
      const std::filesystem::path path = std::filesystem::path(SPECTRAE_UI_GOLDEN_DIR) / name;
      if (update) {
        write_ppm(path, actual);
        continue;
      }
      const RgbaImage golden = read_ppm(path);
      REQUIRE(golden.width == actual.width);
      REQUIRE(golden.height == actual.height);
      int worst = 0;
      std::size_t worst_at = 0;
      for (std::size_t i = 0; i < golden.rgba.size(); ++i) {
        const int diff = std::abs(int{golden.rgba[i]} - int{actual.rgba[i]});
        if (diff > worst) {
          worst = diff;
          worst_at = i / 4U;
        }
      }
      INFO("worst at x=" << worst_at % golden.width << " y=" << worst_at / golden.width);
      CHECK(worst <= kTolerance);
    }
  }
}

// Order -------------------------------------------------------------------------------------------

TEST_CASE("A rectangle drawn after text covers it", "[ui][raster]") {
  const DrawTextCmd text{.text = "Text", .x = 2.0F, .y = 8.0F, .color_rgba = kWhite};
  const DrawRectCmd sheet{
      .rect = {0.0F, 0.0F, 40.0F, 40.0F}, .fill_rgba = kBlue, .border_rgba = kNone};

  const RgbaImage plain = draw({sheet});
  CHECK(draw({text}).rgba != ui::make_solid_image(40, 40, kNone).rgba);
  CHECK(draw({text, sheet}).rgba == plain.rgba);
  CHECK(draw({sheet, text}).rgba != plain.rgba);
}

TEST_CASE("Every kind of command covers what came before it", "[ui][raster]") {
  MapImages images;
  images.images["picture"] = ui::make_solid_image(2, 2, kGreen);
  const DrawRectCmd red{
      .rect = {0.0F, 0.0F, 40.0F, 40.0F}, .fill_rgba = kRed, .border_rgba = kNone};
  const std::vector<DrawCmd> kinds{
      DrawRectCmd{.rect = {5.0F, 5.0F, 30.0F, 30.0F}, .fill_rgba = kGreen, .border_rgba = kNone},
      DrawTextCmd{.text = "H", .x = 5.0F, .y = 5.0F, .color_rgba = kGreen, .density = 1.5F},
      DrawIconCmd{
          .icon = IconId::HeartFilled, .rect = {5.0F, 5.0F, 30.0F, 30.0F}, .tint_rgba = kGreen},
      DrawImageCmd{.key = "picture", .rect = {5.0F, 5.0F, 30.0F, 30.0F}},
      DrawArcCmd{.center_x = 20.0F,
                 .center_y = 20.0F,
                 .radius = 10.0F,
                 .stroke_width = 6.0F,
                 .color_rgba = kGreen},
  };
  for (const DrawCmd& command : kinds) {
    INFO("kind " << command.index());
    const DrawInputs inputs = progress(1.0F, &images);
    const RgbaImage above = draw({red, command}, 40, 1.0F, inputs);
    const bool shows = [&] {
      for (std::uint32_t i = 0; i < 1600U; ++i) {
        if (same(pixel(above, i % 40U, i / 40U), kGreen)) {
          return true;
        }
      }
      return false;
    }();
    CHECK(shows);
    CHECK(draw({command, red}, 40, 1.0F, inputs).rgba == draw({red}).rgba);
  }
}

// Rectangle ---------------------------------------------------------------------------------------

TEST_CASE("Rectangle edges are anti-aliased", "[ui][raster]") {
  const auto rect = [](Rect r, float radius) {
    return DrawRectCmd{
        .rect = r, .fill_rgba = kWhite, .border_rgba = kNone, .corner_radius = radius};
  };
  // On whole pixels: solid up to the edge, nothing beyond.
  const RgbaImage sharp = draw({rect({10.0F, 10.0F, 20.0F, 10.0F}, 0.0F)});
  CHECK(ink(sharp) == 200.0);
  CHECK(pixel(sharp, 10, 10).a == 255U);
  CHECK(pixel(sharp, 9, 10).a == 0U);

  // Between pixels: partly covered on both sides.
  const RgbaImage shifted = draw({rect({10.25F, 10.0F, 20.0F, 10.0F}, 0.0F)});
  CHECK(static_cast<int>(pixel(shifted, 10, 15).a) == Approx(191).margin(1));
  CHECK(static_cast<int>(pixel(shifted, 30, 15).a) == Approx(64).margin(1));

  // A circle covers its area.
  const RgbaImage circle = draw({rect({5.0F, 5.0F, 30.0F, 30.0F}, 15.0F)});
  CHECK(ink(circle) == Approx(std::numbers::pi * 225.0).epsilon(0.005));
}

TEST_CASE("A border lies inside the edge and does not double up with the fill", "[ui][raster]") {
  const ColorRgba half{0, 0, 255, 128};
  const RgbaImage img = draw({DrawRectCmd{.rect = {10.0F, 10.0F, 20.0F, 20.0F},
                                          .fill_rgba = {255, 0, 0, 128},
                                          .border_rgba = half,
                                          .border_width = 2.0F}});
  CHECK(same(pixel(img, 10, 20), {0, 0, 128, 128}));
  CHECK(same(pixel(img, 11, 20), {0, 0, 128, 128}));
  CHECK(same(pixel(img, 12, 20), {128, 0, 0, 128}));
  CHECK(pixel(img, 9, 20).a == 0U);
}

// Icon --------------------------------------------------------------------------------------------

TEST_CASE("Every icon draws something of its own inside its box", "[ui][raster][icon]") {
  std::vector<RgbaImage> seen;
  for (int i = 0; i <= static_cast<int>(IconId::Logo); ++i) {
    INFO("icon " << i);
    const RgbaImage img = draw({DrawIconCmd{
        .icon = static_cast<IconId>(i), .rect = {8.0F, 8.0F, 24.0F, 24.0F}, .tint_rgba = kWhite}});
    CHECK(ink(img) > 10.0);
    for (std::uint32_t p = 0; p < 1600U; ++p) {
      const std::uint32_t x = p % 40U;
      const std::uint32_t y = p / 40U;
      if (x < 8U || x >= 32U || y < 8U || y >= 32U) {
        REQUIRE(pixel(img, x, y).a == 0U);
      }
    }
    for (const RgbaImage& other : seen) {
      CHECK(img.rgba != other.rgba);
    }
    seen.push_back(img);
  }
  CHECK(seen.size() == 24U);
}

TEST_CASE("Icons take the tint and scale with their box", "[ui][raster][icon]") {
  const auto icon = [](Rect rect, ColorRgba tint) {
    return DrawIconCmd{.icon = IconId::HeartFilled, .rect = rect, .tint_rgba = tint};
  };
  const RgbaImage green = draw({icon({4.0F, 4.0F, 32.0F, 32.0F}, kGreen)});
  CHECK(same(pixel(green, 20, 20), kGreen));
  const RgbaImage faded = draw({icon({4.0F, 4.0F, 32.0F, 32.0F}, {255, 255, 255, 128})});
  CHECK(pixel(faded, 20, 20).a == 128U);

  const double base = ink(draw({icon({4.0F, 4.0F, 24.0F, 24.0F}, kWhite)}));
  for (const float scale : {1.5F, 3.0F}) {
    const double scaled = ink(draw({icon({4.0F, 4.0F, 24.0F, 24.0F}, kWhite)}, 40, scale));
    CHECK(scaled == Approx(base * scale * scale).epsilon(0.02));
  }
  // Centered in a box that is not square.
  CHECK(draw({icon({0.0F, 8.0F, 40.0F, 24.0F}, kWhite)}).rgba ==
        draw({icon({8.0F, 8.0F, 24.0F, 24.0F}, kWhite)}).rgba);
}

TEST_CASE("The logo keeps its own colors and its cut-out shape", "[ui][raster][icon]") {
  // At one pixel per unit of the 512x512 drawing.
  const auto logo = [](ColorRgba tint) {
    return draw({DrawIconCmd{
                    .icon = IconId::Logo, .rect = {0.0F, 0.0F, 512.0F, 512.0F}, .tint_rgba = tint}},
                512);
  };
  const RgbaImage img = logo(kGreen);
  CHECK(same(pixel(img, 256, 330), kWhite));
  // The face: five bars from violet to orange.
  CHECK(same(pixel(img, 161, 238), {0x7A, 0x2B, 0xE0, 255}));
  CHECK(same(pixel(img, 209, 238), {0xB5, 0x26, 0x9E, 255}));
  CHECK(same(pixel(img, 256, 238), {0xDB, 0x2B, 0x62, 255}));
  CHECK(same(pixel(img, 303, 238), {0xE8, 0x48, 0x1F, 255}));
  CHECK(same(pixel(img, 351, 238), {0xE0, 0x74, 0x00, 255}));
  // Outside the body: beside the head, under both arches of the hem, and below it.
  CHECK(pixel(img, 125, 110).a == 0U);
  CHECK(pixel(img, 201, 395).a == 0U);
  CHECK(pixel(img, 311, 395).a == 0U);
  CHECK(pixel(img, 256, 425).a == 0U);

  CHECK(pixel(logo({0, 0, 0, 128}), 256, 330).a == 128U);
}

// Image -------------------------------------------------------------------------------------------

TEST_CASE("Images fill their box from the center of the picture", "[ui][raster][image]") {
  MapImages images;
  images.images["wide"] = test_picture();
  RgbaImage tall = ui::make_solid_image(2, 6, kGreen);
  std::fill_n(tall.rgba.begin(), 16, std::uint8_t{255});    // Rows 0 and 1 are white.
  std::fill_n(tall.rgba.end() - 16, 16, std::uint8_t{255}); // Rows 4 and 5 too.
  images.images["tall"] = tall;
  const DrawInputs inputs = progress(0.0F, &images);

  // At its own size, every pixel is copied.
  const RgbaImage copy =
      draw({DrawImageCmd{.key = "wide", .rect = {0.0F, 0.0F, 8.0F, 4.0F}}}, 8, 1.0F, inputs);
  for (std::uint32_t i = 0; i < 32U; ++i) {
    CHECK(same(pixel(copy, i % 8U, i / 8U), pixel(images.images["wide"], i % 8U, i / 8U)));
  }

  // A square shows the middle half of the wide picture: green left, white right, the ends only
  // blend in at the edges.
  const RgbaImage square =
      draw({DrawImageCmd{.key = "wide", .rect = {0.0F, 0.0F, 40.0F, 40.0F}}}, 40, 1.0F, inputs);
  CHECK(same(pixel(square, 5, 5), kGreen));
  CHECK(same(pixel(square, 34, 5), kWhite));
  CHECK(same(pixel(square, 5, 38), {20, 20, 20, 255}));

  // And the middle third of the tall one.
  const RgbaImage middle =
      draw({DrawImageCmd{.key = "tall", .rect = {0.0F, 0.0F, 40.0F, 40.0F}}}, 40, 1.0F, inputs);
  CHECK(same(pixel(middle, 20, 12), kGreen));
  CHECK(same(pixel(middle, 20, 27), kGreen));
}

TEST_CASE("Shrunk images average the pixels they cover", "[ui][raster][image]") {
  MapImages images;
  RgbaImage checker = ui::make_solid_image(64, 64, {0, 0, 0, 255});
  for (std::uint32_t i = 0; i < 64U * 64U; ++i) {
    if ((i % 64U + i / 64U) % 2U == 0U) {
      std::fill_n(checker.rgba.begin() + static_cast<std::ptrdiff_t>(i) * 4, 3, std::uint8_t{255});
    }
  }
  images.images["checker"] = checker;
  const RgbaImage img = draw({DrawImageCmd{.key = "checker", .rect = {0.0F, 0.0F, 8.0F, 8.0F}}}, 8,
                             1.0F, progress(0.0F, &images));
  for (std::uint32_t i = 0; i < 64U; ++i) {
    CHECK(static_cast<int>(pixel(img, i % 8U, i / 8U).g) == Approx(128).margin(1));
  }
}

TEST_CASE("Images have round corners, and transparent ones let the backdrop through",
          "[ui][raster][image]") {
  MapImages images;
  images.images["half"] = ui::make_solid_image(4, 4, {255, 0, 0, 128});
  const RgbaImage img = draw(
      {DrawImageCmd{.key = "half", .rect = {0.0F, 0.0F, 40.0F, 40.0F}, .corner_radius = 12.0F}}, 40,
      1.0F, progress(0.0F, &images));
  CHECK(pixel(img, 0, 0).a == 0U);
  CHECK(pixel(img, 39, 39).a == 0U);
  CHECK(same(pixel(img, 20, 20), {128, 0, 0, 128}));
}

TEST_CASE("A missing or broken image draws the raised color", "[ui][raster][image]") {
  MapImages images;
  images.images["empty"] = RgbaImage{};
  images.images["short"] = RgbaImage{.width = 4, .height = 4, .rgba = {1, 2, 3, 4}};
  const Rect rect{4.0F, 4.0F, 30.0F, 20.0F};
  const RgbaImage raised = draw({DrawRectCmd{.rect = rect,
                                             .fill_rgba = ui::UiTheme{}.raised,
                                             .border_rgba = kNone,
                                             .corner_radius = 8.0F}});
  REQUIRE(ink(raised) > 0.0);
  for (const char* key : {"nope", "empty", "short"}) {
    INFO(key);
    const DrawImageCmd image{.key = key, .rect = rect, .corner_radius = 8.0F};
    CHECK(draw({image}, 40, 1.0F, progress(0.0F, &images)).rgba == raised.rgba);
    CHECK(draw({image}).rgba == raised.rgba); // No provider at all.
  }
}

// Arc ---------------------------------------------------------------------------------------------

TEST_CASE("The arc follows the animation value without a new draw list", "[ui][raster][arc]") {
  const DrawArcCmd arc{.center_x = 20.0F,
                       .center_y = 20.0F,
                       .radius = 14.0F,
                       .stroke_width = 4.0F,
                       .color_rgba = kWhite};
  const double ring = 2.0 * std::numbers::pi * 14.0 * 4.0;
  const double caps = std::numbers::pi * 4.0;

  CHECK(ink(draw({arc})) == 0.0); // Nothing at 0, not even the caps.
  CHECK(ink(draw({arc}, 40, 1.0F, progress(0.25F))) == Approx(ring * 0.25 + caps).epsilon(0.01));
  CHECK(ink(draw({arc}, 40, 1.0F, progress(0.75F))) == Approx(ring * 0.75 + caps).epsilon(0.01));
  const RgbaImage full = draw({arc}, 40, 1.0F, progress(1.0F));
  CHECK(ink(full) == Approx(ring).epsilon(0.01));

  // Starts at the top and runs clockwise.
  const RgbaImage quarter = draw({arc}, 40, 1.0F, progress(0.25F));
  CHECK(pixel(quarter, 30, 10).a == 255U);
  CHECK(pixel(quarter, 10, 10).a == 0U);
  CHECK(pixel(quarter, 10, 30).a == 0U);
  CHECK(pixel(quarter, 30, 30).a == 0U);

  // The same on every side, with no seam where it closes.
  for (std::uint32_t i = 0; i < 40U; ++i) {
    CHECK(std::abs(int{pixel(full, i, 6).a} - int{pixel(full, 6, i).a}) <= 1);
    CHECK(std::abs(int{pixel(full, i, 6).a} - int{pixel(full, i, 33).a}) <= 1);
  }
}

TEST_CASE("Animation values are held between 0 and 1", "[ui][arc]") {
  const auto value = [](float v) {
    return ui::animation_value(ui::AnimationTag::ChangeProgress, {.change_progress = v});
  };
  CHECK(value(0.4F) == 0.4F);
  CHECK(value(-1.0F) == 0.0F);
  CHECK(value(7.0F) == 1.0F);
  CHECK(value(kInf) == 1.0F);
  CHECK(value(kNan) == 0.0F);
}

TEST_CASE("A panel's command fades and slides in, and others stay", "[ui][raster]") {
  constexpr ui::Surface kPanel = ui::panel_surface(ui::UiScreen::Controls);
  MapImages images;
  images.images["picture"] = ui::make_solid_image(2, 2, kGreen);
  const Rect box{10.0F, 10.0F, 10.0F, 10.0F};
  const DrawRectCmd still{.rect = {30.0F, 0.0F, 4.0F, 4.0F}, .fill_rgba = kWhite};
  DrawList list{.width = 40, .height = 40, .commands = {still}, .slide_distance = 12.0F};
  const auto at = [&](const DrawCmd& command, float reveal) {
    list.commands = {still, command};
    RgbaImage img = ui::make_solid_image(40, 40, kNone);
    ui::rasterize_draw_list(
        img, list, 1.0F, 1.0F,
        {.images = &images,
         .animation = {.change_progress = 1.0F, .reveals = ui::all_revealed(reveal)}});
    CHECK(pixel(img, 31, 1).a == 255U);
    return img;
  };
  const std::vector<DrawCmd> kinds{
      DrawRectCmd{.rect = box,
                  .clip_rect = box,
                  .fill_rgba = kGreen,
                  .border_rgba = kNone,
                  .surface = kPanel},
      DrawIconCmd{.icon = IconId::HeartFilled,
                  .rect = {5.0F, 5.0F, 20.0F, 20.0F},
                  .clip_rect = box,
                  .tint_rgba = kGreen,
                  .surface = kPanel},
      DrawImageCmd{.key = "picture", .rect = box, .clip_rect = box, .surface = kPanel},
      DrawImageCmd{.key = "missing",
                   .rect = box,
                   .clip_rect = box,
                   .placeholder_rgba = kGreen,
                   .surface = kPanel},
      DrawArcCmd{.center_x = 15.0F,
                 .center_y = 15.0F,
                 .radius = 1.0F,
                 .stroke_width = 8.0F,
                 .clip_rect = box,
                 .color_rgba = kGreen,
                 .surface = kPanel},
  };
  for (const DrawCmd& command : kinds) {
    INFO("kind " << command.index());
    const RgbaImage rest = at(command, 1.0F);
    CHECK(same(pixel(rest, 15, 14), kGreen));
    const RgbaImage half = at(command, 0.5F); // Six pixels lower, clip included.
    CHECK(pixel(half, 15, 14).a == 0U);
    CHECK(static_cast<int>(pixel(half, 15, 20).a) == Approx(128).margin(1));
    CHECK(pixel(half, 15, 26).a == 0U);
    CHECK(ink(at(command, 0.0F)) == 16.0); // Only the command that stays.
  }

  const DrawTextCmd text{
      .text = "Text", .x = 2.0F, .y = 2.0F, .color_rgba = kWhite, .surface = kPanel};
  DrawTextCmd lower = text;
  lower.y += 3.0F;
  lower.color_rgba.a = 191;
  CHECK(at(text, 0.75F).rgba == at(lower, 1.0F).rgba);

  // A message fades in its place.
  DrawTextCmd message = text;
  message.surface = ui::message_surface(ui::UiScreen::Controls);
  lower.y = text.y;
  CHECK(at(message, 0.75F).rgba == at(lower, 1.0F).rgba);
}

// All commands ------------------------------------------------------------------------------------

TEST_CASE("Clip rectangles cut every kind of command at any scale", "[ui][raster]") {
  MapImages images;
  images.images["picture"] = test_picture();
  const Rect box{0.0F, 0.0F, 40.0F, 40.0F};
  const Rect clip{10.0F, 14.0F, 16.0F, 8.0F};
  const std::vector<DrawCmd> kinds{
      DrawRectCmd{.rect = box, .clip_rect = clip, .fill_rgba = kWhite, .border_rgba = kNone},
      DrawTextCmd{.text = "WWWW", .y = 5.0F, .clip_rect = clip, .color_rgba = kWhite},
      DrawIconCmd{.icon = IconId::HeartFilled, .rect = box, .clip_rect = clip},
      DrawImageCmd{.key = "picture", .rect = box, .clip_rect = clip},
      DrawArcCmd{.center_x = 20.0F,
                 .center_y = 20.0F,
                 .radius = 8.0F,
                 .stroke_width = 6.0F,
                 .clip_rect = clip,
                 .color_rgba = kWhite},
  };
  for (const DrawCmd& command : kinds) {
    for (const float scale : {1.0F, 1.5F, 3.0F}) {
      INFO("kind " << command.index() << " scale " << scale);
      const RgbaImage img = draw({command}, 40, scale, progress(1.0F, &images));
      CHECK(ink(img) > 0.0);
      for (std::uint32_t p = 0; p < img.width * img.height; ++p) {
        const auto x = static_cast<float>(p % img.width);
        const auto y = static_cast<float>(p / img.width);
        if (x < clip.x * scale || x >= (clip.x + clip.w) * scale || y < clip.y * scale ||
            y >= (clip.y + clip.h) * scale) {
          REQUIRE(img.rgba[p * 4U + 3U] == 0U);
        }
      }
    }
  }
}

TEST_CASE("Unusable geometry draws nothing", "[ui][raster]") {
  for (const float bad : {kNan, kInf, -kInf}) {
    INFO(bad);
    const Rect rects[] = {{bad, 0.0F, 9.0F, 9.0F},
                          {0.0F, bad, 9.0F, 9.0F},
                          {0.0F, 0.0F, bad, 9.0F},
                          {0.0F, 0.0F, 9.0F, bad}};
    for (const Rect& r : rects) {
      CHECK(ink(draw({DrawRectCmd{.rect = r, .fill_rgba = kWhite, .border_rgba = kNone},
                      DrawIconCmd{.rect = r}, DrawImageCmd{.key = "x", .rect = r}})) == 0.0);
      CHECK(ink(draw({DrawRectCmd{.rect = {0.0F, 0.0F, 9.0F, 9.0F},
                                  .clip_rect = r,
                                  .fill_rgba = kWhite,
                                  .border_rgba = kNone}})) == 0.0);
    }
    const DrawArcCmd good{.center_x = 20.0F,
                          .center_y = 20.0F,
                          .radius = 9.0F,
                          .stroke_width = 2.0F,
                          .color_rgba = kWhite};
    for (float DrawArcCmd::* field :
         {&DrawArcCmd::center_x, &DrawArcCmd::center_y, &DrawArcCmd::radius,
          &DrawArcCmd::stroke_width, &DrawArcCmd::start_angle}) {
      DrawArcCmd arc = good;
      arc.*field = bad;
      CHECK(ink(draw({arc}, 40, 1.0F, progress(0.5F))) == 0.0);
    }
  }
  // Without area, off the target, or absurdly large.
  for (const Rect& r : {Rect{5.0F, 5.0F, 0.0F, 9.0F}, Rect{5.0F, 5.0F, 9.0F, -4.0F},
                        Rect{-50.0F, 0.0F, 40.0F, 40.0F}, Rect{1e30F, 0.0F, 9.0F, 9.0F}}) {
    CHECK(ink(draw({DrawRectCmd{.rect = r, .fill_rgba = kWhite, .border_rgba = kNone},
                    DrawIconCmd{.rect = r}, DrawImageCmd{.key = "x", .rect = r}})) == 0.0);
  }
  CHECK(ink(draw({DrawIconCmd{.rect = {0.0F, 0.0F, 1e9F, 1e9F}}})) == 0.0);
}

TEST_CASE("SoftwareOverlayRenderer takes images and animation values", "[ui][raster]") {
  // Today's layout draws neither, so the same overlay must come out with and without them.
  MapImages images;
  const ui::Viewport vp{"small", 640, 360, 1.0F, false};
  ui::UiState state;
  state.screen = ui::UiScreen::Controls;
  const ui::LayoutResult layout = ui::compute_layout(state, vp, ui::InputMode::Pointer);
  RgbaImage plain = ui::make_solid_image(640, 360, kNone);
  RgbaImage with_inputs = plain;
  ui::SoftwareOverlayRenderer(plain).render_overlay(state, layout);
  ui::SoftwareOverlayRenderer renderer(with_inputs, &images);
  state.ring_progress = 0.5F;
  renderer.render_overlay(state, layout);
  CHECK(ink(plain) > 0.0);
  CHECK(with_inputs.rgba == plain.rgba);
}

} // namespace
} // namespace spectrae
