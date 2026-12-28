#include "adapters/render_gl/headless_egl.hpp"
#include "adapters/render_gl/image_buffer.hpp"
#include "adapters/render_gl/offscreen_framebuffer.hpp"
#include "app/session.hpp"
#include "ports/i_clock.hpp"
#include "shell/controller.hpp"
#include "shell/gl_overlay_renderer.hpp"
#include "shell/host_support.hpp"
#include "spectrae_gl/gl.hpp"
#include "ui/layout.hpp"
#include "ui/scene_registry.hpp"
#include "ui/software_raster.hpp"

#include "contract/null_visualizer_engine.hpp"

#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace spectrae {
namespace {

using adapters::render_gl::HeadlessEglContext;
using adapters::render_gl::HeadlessGlApi;
using adapters::render_gl::ImageBuffer;
using adapters::render_gl::OffscreenFramebuffer;
using shell::GlOverlayRenderer;
using ui::ColorRgba;
using ui::DrawArcCmd;
using ui::DrawIconCmd;
using ui::DrawImageCmd;
using ui::DrawList;
using ui::DrawRectCmd;
using ui::DrawTextCmd;
using ui::IconId;
using ui::RgbaImage;

constexpr ColorRgba kWhite{255, 255, 255, 255};
constexpr ColorRgba kNone{0, 0, 0, 0};

// Both APIs the hosts run on.
HeadlessEglContext& context(HeadlessGlApi api) {
  static HeadlessEglContext gles(HeadlessGlApi::Gles30);
  static HeadlessEglContext core(HeadlessGlApi::GlCore33);
  HeadlessEglContext& ctx = api == HeadlessGlApi::Gles30 ? gles : core;
  ctx.make_current();
  return ctx;
}

// An output framebuffer that starts out as a picture, like the visual under the overlay.
class Canvas {
public:
  explicit Canvas(const RgbaImage& background)
      : fbo_(background.width, background.height), background_(background) {
    reset();
  }

  void reset() {
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    std::vector<std::uint8_t> bottom_up;
    const std::size_t row = std::size_t{background_.width} * 4U;
    for (std::size_t y = background_.height; y-- > 0;) {
      const auto begin = background_.rgba.begin() + static_cast<std::ptrdiff_t>(y * row);
      bottom_up.insert(bottom_up.end(), begin, begin + static_cast<std::ptrdiff_t>(row));
    }
    const auto w = static_cast<GLsizei>(background_.width);
    const auto h = static_cast<GLsizei>(background_.height);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, bottom_up.data());
    GLuint source = 0;
    glGenFramebuffers(1, &source);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, source);
    glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo_.target().framebuffer);
    glBlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glDeleteFramebuffers(1, &source);
    glBindTexture(GL_TEXTURE_2D, 0);
    glDeleteTextures(1, &texture);
  }

  [[nodiscard]] GlOverlayRenderer::Target target() const {
    return {fbo_.target().framebuffer, background_.width, background_.height};
  }
  [[nodiscard]] ImageBuffer pixels() const {
    return fbo_.read_pixels();
  }

private:
  OffscreenFramebuffer fbo_;
  RgbaImage background_;
};

struct Difference {
  int worst = 0;
  std::size_t worst_at = 0;
  double mean = 0.0;
};

Difference compare(const std::vector<std::uint8_t>& a, const std::vector<std::uint8_t>& b) {
  REQUIRE(a.size() == b.size());
  Difference result;
  double sum = 0.0;
  for (std::size_t i = 0; i < a.size(); ++i) {
    const int diff = std::abs(int{a[i]} - int{b[i]});
    sum += diff;
    if (diff > result.worst) {
      result.worst = diff;
      result.worst_at = i / 4U;
    }
  }
  result.mean = sum / static_cast<double>(a.size());
  return result;
}

class MapImages final : public ui::IImageProvider {
public:
  std::map<std::string, RgbaImage, std::less<>> images;
  int asked = 0;

  const RgbaImage* find_image(std::string_view key) override {
    ++asked;
    const auto it = images.find(key);
    return it != images.end() ? &it->second : nullptr;
  }
};

// A smooth picture: hard edges would show the different filters instead of a wrong position.
RgbaImage picture(std::uint32_t width, std::uint32_t height) {
  RgbaImage img = ui::make_solid_image(width, height, kWhite);
  for (std::uint32_t y = 0; y < height; ++y) {
    for (std::uint32_t x = 0; x < width; ++x) {
      std::uint8_t* pixel = &img.rgba[(std::size_t{y} * width + x) * 4U];
      pixel[0] = static_cast<std::uint8_t>(255U * x / (width - 1U));
      pixel[1] = static_cast<std::uint8_t>(255U * y / (height - 1U));
      pixel[2] = static_cast<std::uint8_t>(255U - pixel[0] / 2U);
    }
  }
  return img;
}

// One test per viewport: together they take minutes on a software GPU, so CTest runs them in
// parallel and its time limit applies to each.
constexpr std::size_t kViewportCount = 9;

TEST_CASE("The gallery scenes are compared in every viewport", "[render][overlay]") {
  CHECK(ui::default_viewports().size() == kViewportCount);
}

TEMPLATE_TEST_CASE_SIG("GlOverlayRenderer draws the gallery scenes like the software renderer",
                       "[render][overlay]", ((std::size_t Index), Index), 0, 1, 2, 3, 4, 5, 6, 7,
                       8) {
  // Rounding to 8 bits happens once on the GPU and in several steps in software.
  constexpr int kTolerance = 3;
  static_assert(Index < kViewportCount);
  const ui::Viewport viewport = ui::default_viewports().at(Index);
  const RgbaImage background = ui::make_test_pattern(viewport.width, viewport.height);
  const ui::InputMode mode = ui::default_input_mode(viewport);
  for (const ui::SceneSpec& scene : ui::default_scenes()) {
    RgbaImage expected = background;
    ui::SoftwareOverlayRenderer(expected).render_overlay(
        scene.state, ui::compute_layout(scene.state, viewport, mode));
    for (const HeadlessGlApi api : {HeadlessGlApi::Gles30, HeadlessGlApi::GlCore33}) {
      INFO(viewport.name << " " << scene.id << " core33=" << (api == HeadlessGlApi::GlCore33));
      context(api);
      const Canvas canvas(background);
      GlOverlayRenderer renderer;
      renderer.set_frame(canvas.target(), 1);
      renderer.render_overlay(scene.state, ui::compute_layout(scene.state, viewport, mode));
      const Difference diff = compare(canvas.pixels().rgba, expected.rgba);
      INFO("worst at x=" << diff.worst_at % viewport.width
                         << " y=" << diff.worst_at / viewport.width);
      CHECK(diff.worst <= kTolerance);
      CHECK(glGetError() == GL_NO_ERROR);
    }
  }
}

// Every kind of command, at positions between pixels, over and under each other.
DrawList every_command() {
  const ui::UiTheme theme;
  DrawList list{.width = 320, .height = 240, .commands = {}};
  const auto add = [&list](const ui::DrawCmd& command) { list.commands.push_back(command); };
  add(DrawRectCmd{.rect = {10.3F, 12.6F, 200.2F, 90.5F},
                  .fill_rgba = theme.pane,
                  .border_rgba = theme.accent,
                  .border_width = 2.5F,
                  .corner_radius = 30.0F});
  add(DrawTextCmd{
      .text = "Sphere \xC3\xA9", .x = 30.4F, .y = 20.7F, .color_rgba = theme.ink, .density = 1.6F});
  add(DrawTextCmd{.text = "Cut off here",
                  .x = 30.4F,
                  .y = 60.2F,
                  .max_width = 51.3F,
                  .color_rgba = theme.ink_secondary});
  add(DrawIconCmd{
      .icon = IconId::Heart, .rect = {150.2F, 30.1F, 40.0F, 33.0F}, .tint_rgba = theme.accent});
  add(DrawImageCmd{.key = "large", .rect = {20.5F, 120.2F, 120.0F, 67.5F}, .corner_radius = 14.0F});
  add(DrawRectCmd{.rect = {40.0F, 130.0F, 60.0F, 20.0F},
                  .fill_rgba = theme.pane,
                  .border_rgba = kNone,
                  .corner_radius = 10.0F});
  add(DrawImageCmd{.key = "small", .rect = {150.0F, 120.0F, 60.0F, 90.0F}, .corner_radius = 8.0F});
  add(DrawImageCmd{.key = "large",
                   .rect = {215.0F, 120.0F, 40.0F, 40.0F},
                   .clip_rect = ui::Rect{220.0F, 100.0F, 20.0F, 50.5F},
                   .opacity = 0.5F});
  add(DrawImageCmd{.key = "missing", .rect = {215.0F, 170.0F, 40.0F, 40.0F}});
  add(DrawIconCmd{.icon = IconId::Logo,
                  .rect = {225.0F, 10.0F, 80.0F, 80.0F},
                  .clip_rect = ui::Rect{230.0F, 20.0F, 100.0F, 60.0F},
                  .tint_rgba = {0, 0, 0, 200}});
  const DrawArcCmd arc{.center_x = 284.4F,
                       .center_y = 140.1F,
                       .radius = 24.0F,
                       .stroke_width = 5.0F,
                       .color_rgba = theme.accent};
  add(arc);
  DrawArcCmd clipped = arc;
  clipped.center_y = 200.0F;
  clipped.clip_rect = ui::Rect{270.0F, 170.0F, 200.0F, 45.0F};
  add(clipped);
  return list;
}

TEST_CASE("GlOverlayRenderer draws every kind of command like the software renderer",
          "[render][overlay]") {
  context(GENERATE(HeadlessGlApi::Gles30, HeadlessGlApi::GlCore33));
  MapImages images;
  images.images["large"] = picture(400, 225);
  images.images["small"] = picture(20, 30);
  DrawList list = every_command();
  list.slide_distance = 18.0F;
  list.drawers[ui::panel_surface(ui::UiScreen::Library)] = 0.75F * static_cast<float>(list.height);
  const ui::Surface surface = GENERATE(
      ui::kStill, ui::panel_surface(ui::UiScreen::About), ui::panel_surface(ui::UiScreen::Library),
      ui::message_surface(ui::UiScreen::Controls), ui::message_surface(ui::UiScreen::About));
  for (ui::DrawCmd& command : list.commands) {
    std::visit([surface](auto& cmd) { cmd.surface = surface; }, command);
  }
  const RgbaImage background = ui::make_test_pattern(list.width, list.height);
  Canvas canvas(background);
  GlOverlayRenderer renderer(&images);
  renderer.set_frame(canvas.target(), 0);
  renderer.set_draw_list(list);

  for (const float progress : {0.0F, 0.004F, 0.3F, 0.5F, 0.8F, 1.0F}) {
    ui::AnimationValues animation{.change_progress = progress};
    animation.reveals[surface] = progress;
    INFO("progress " << progress << " surface " << static_cast<int>(surface));
    RgbaImage expected = background;
    ui::rasterize_draw_list(expected, list, 1.0F, 1.0F,
                            {.images = &images, .animation = animation});
    canvas.reset();
    renderer.draw(animation);
    const Difference diff = compare(canvas.pixels().rgba, expected.rgba);
    INFO("worst at x=" << diff.worst_at % list.width << " y=" << diff.worst_at / list.width);
    CHECK(diff.worst <= 5);
    CHECK(diff.mean < 0.2);
  }
  CHECK(glGetError() == GL_NO_ERROR);
}

TEST_CASE("A hidden overlay costs no draw call and no upload", "[render][overlay]") {
  context(HeadlessGlApi::Gles30);
  const ui::Viewport viewport = ui::desktop_viewport();
  const Canvas canvas(ui::make_solid_image(viewport.width, viewport.height, {10, 20, 30, 255}));
  const ImageBuffer before = canvas.pixels();
  GlOverlayRenderer renderer;
  const ui::UiState hidden;
  for (std::uint64_t revision = 0; revision < 5U; ++revision) {
    renderer.set_frame(canvas.target(), revision);
    renderer.render_overlay(hidden, ui::compute_layout(hidden, viewport, ui::InputMode::Pointer));
  }
  CHECK(renderer.stats().layouts == 0U);
  CHECK(renderer.stats().draw_calls == 0U);
  CHECK(renderer.stats().texture_uploads == 0U);
  CHECK(canvas.pixels().rgba == before.rgba);
}

TEST_CASE("Idle controls upload nothing after the first frame", "[render][overlay]") {
  context(HeadlessGlApi::Gles30);
  const ui::Viewport viewport = ui::mobile_viewport();
  const Canvas canvas(ui::make_solid_image(viewport.width, viewport.height, {0, 0, 0, 255}));
  GlOverlayRenderer renderer;
  ui::UiState state;
  state.screen = ui::UiScreen::Controls;
  state.title = "Sphere";
  const auto frame = [&](std::uint64_t revision, const ui::Viewport& size) {
    renderer.set_frame(canvas.target(), revision);
    renderer.render_overlay(state, ui::compute_layout(state, size, ui::InputMode::Touch));
  };
  frame(1, viewport);
  const GlOverlayRenderer::Stats first = renderer.stats();
  CHECK(first.layouts == 1U);
  CHECK(first.texture_uploads == 1U); // All glyphs together.
  CHECK(first.draw_calls == 1U);

  for (int i = 0; i < 60; ++i) {
    state.ring_progress = static_cast<float>(i) / 60.0F;
    frame(1, viewport);
  }
  CHECK(renderer.stats().layouts == first.layouts);
  CHECK(renderer.stats().texture_uploads == first.texture_uploads);
  CHECK(renderer.stats().draw_calls == first.draw_calls + 60U);

  // A new revision lays out again, but known glyphs stay where they are.
  frame(2, viewport);
  CHECK(renderer.stats().layouts == first.layouts + 1U);
  CHECK(renderer.stats().texture_uploads == first.texture_uploads);

  // So does another viewport at the same revision, such as after unfolding.
  ui::Viewport taller = viewport;
  taller.height += 100;
  frame(2, taller);
  CHECK(renderer.stats().layouts == first.layouts + 2U);
}

TEST_CASE("A moving ring needs no new geometry", "[render][overlay]") {
  context(HeadlessGlApi::Gles30);
  const Canvas canvas(ui::make_solid_image(64, 64, {0, 0, 0, 255}));
  GlOverlayRenderer renderer;
  renderer.set_frame(canvas.target(), 0);
  renderer.set_draw_list({.width = 64,
                          .height = 64,
                          .commands = {DrawArcCmd{.center_x = 32.0F,
                                                  .center_y = 32.0F,
                                                  .radius = 20.0F,
                                                  .stroke_width = 6.0F,
                                                  .color_rgba = kWhite}}});
  double light = -1.0;
  for (int i = 0; i <= 10; ++i) {
    renderer.draw({.change_progress = static_cast<float>(i) / 10.0F});
    const double now = canvas.pixels().mean_luminance();
    CHECK(now > light);
    light = now;
  }
  CHECK(renderer.stats().layouts == 1U);
  CHECK(renderer.stats().texture_uploads == 0U);
}

TEST_CASE("The controls slide and fade like in the software renderer", "[render][overlay]") {
  ui::UiState state;
  state.screen = ui::UiScreen::Controls;
  state.title = "Sphere";
  state.author = "Geiss";
  state.seconds_left = 13;
  state.ring_progress = 0.35F;
  state.show_performance = true; // Stays in place.
  state.message = ui::UiMessage::Liked;
  for (const ui::Viewport& viewport : ui::default_viewports()) {
    const RgbaImage background = ui::make_test_pattern(viewport.width, viewport.height);
    const ui::InputMode mode = ui::default_input_mode(viewport);
    context(HeadlessGlApi::Gles30);
    Canvas canvas(background);
    GlOverlayRenderer renderer;
    renderer.set_frame(canvas.target(), 1);
    for (const float reveal : {0.05F, 0.5F, 0.9F, 1.0F}) {
      INFO(viewport.name << " reveal " << reveal);
      state.reveals = ui::all_revealed(reveal);
      RgbaImage expected = background;
      ui::SoftwareOverlayRenderer(expected).render_overlay(
          state, ui::compute_layout(state, viewport, mode));
      canvas.reset();
      renderer.render_overlay(state, ui::compute_layout(state, viewport, mode));
      const Difference diff = compare(canvas.pixels().rgba, expected.rgba);
      INFO("worst at x=" << diff.worst_at % viewport.width
                         << " y=" << diff.worst_at / viewport.width);
      CHECK(diff.worst <= 5);
    }
    CHECK(renderer.stats().layouts == 1U);
  }
}

TEST_CASE("Showing and hiding the controls lays out once each way and uploads glyphs once",
          "[render][overlay]") {
  context(HeadlessGlApi::Gles30);
  constexpr double kFrame = 1.0 / 120.0;
  ports::FixedClock clock(kFrame);
  contract::NullVisualizerEngine engine;
  shell::BuiltinPresetRepository repository(
      {{.id = "a", .name = "Sphere", .path = "a", .tier = core::PresetTier::TvSafe}});
  app::Session session(clock, nullptr, &engine, &repository);
  session.start();
  session.tick({0, 64, 64});
  shell::Controller controller;
  const ui::Viewport viewport = ui::mobile_viewport();
  controller.set_viewport(viewport);
  controller.set_input_mode(ui::InputMode::Touch);
  controller.bind_director(&session.director());
  const ui::UiState& state = controller.state();
  const float& reveal = state.reveals[ui::panel_surface(ui::UiScreen::Controls)];

  const Canvas canvas(ui::make_solid_image(viewport.width, viewport.height, {0, 0, 0, 255}));
  GlOverlayRenderer renderer;
  // Returns how many frames drew the panel on its way.
  const auto run = [&](int frames) {
    int moving = 0;
    for (int i = 0; i < frames; ++i) {
      session.tick({0, 64, 64});
      controller.tick(kFrame);
      const std::uint64_t draw_calls = renderer.stats().draw_calls;
      renderer.set_frame(canvas.target(), controller.revision());
      renderer.render_overlay(state, ui::compute_layout(state, viewport, ui::InputMode::Touch));
      CHECK(renderer.stats().draw_calls == draw_calls + (state.has_content() ? 1U : 0U));
      moving += state.has_content() && reveal < 1.0F ? 1 : 0;
    }
    return moving;
  };

  controller.dispatch(ui::UiAction::ShowOverlay);
  const float ring = state.ring_progress;
  CHECK(run(40) >= 24); // 220 ms are 26 frames.
  CHECK(reveal == 1.0F);
  CHECK(state.ring_progress > ring);
  CHECK(renderer.stats().layouts == 1U); // Also the only time glyphs are looked up or rasterized.
  CHECK(renderer.stats().texture_uploads == 1U);

  controller.dispatch(ui::UiAction::HideOverlay);
  CHECK(run(40) >= 20);
  CHECK_FALSE(state.has_content());
  CHECK(renderer.stats().layouts == 2U);
  CHECK(renderer.stats().texture_uploads == 1U);
}

TEST_CASE(
    "Moving between the controls and a sheet draws both, without uploads or layouts per frame",
    "[render][overlay]") {
  context(HeadlessGlApi::Gles30);
  constexpr double kFrame = 1.0 / 30.0;
  const ui::Viewport viewport = GENERATE(Catch::Generators::from_range(ui::default_viewports()));
  const ui::InputMode mode = ui::default_input_mode(viewport);
  INFO(viewport.name);
  shell::Controller controller;
  controller.set_viewport(viewport);
  controller.set_input_mode(mode);
  const ui::UiState& state = controller.state();
  const RgbaImage background = ui::make_test_pattern(viewport.width, viewport.height);
  Canvas canvas(background);
  GlOverlayRenderer renderer;
  const auto draw = [&] {
    renderer.set_frame(canvas.target(), controller.revision());
    renderer.render_overlay(state, ui::compute_layout(state, viewport, mode));
  };
  const auto settle = [&] {
    for (int i = 0; i < 3; ++i) {
      controller.tick(0.15);
      draw();
    }
  };
  controller.dispatch(ui::UiAction::ShowOverlay);
  settle();
  for (const ui::UiScreen screen : {ui::UiScreen::Library, ui::UiScreen::Mood,
                                    ui::UiScreen::Settings, ui::UiScreen::SoundSource}) {
    INFO("screen " << static_cast<int>(screen));
    controller.dispatch(ui::UiAction::OpenScreen, {.screen = screen});
    for (const bool closing : {false, true}) {
      INFO("closing " << closing);
      if (closing) {
        controller.dispatch(ui::UiAction::CloseScreen);
      }
      controller.tick(kFrame);
      draw();
      const GlOverlayRenderer::Stats first = renderer.stats();
      for (int i = 0; i < 5; ++i) {
        controller.tick(kFrame);
        draw();
        CHECK(state.has_leaving());
      }
      CHECK(renderer.stats().layouts == first.layouts);
      CHECK(renderer.stats().texture_uploads == first.texture_uploads);

      // Both renderers agree on a frame with two surfaces on their way.
      RgbaImage expected = background;
      ui::SoftwareOverlayRenderer(expected).render_overlay(
          state, ui::compute_layout(state, viewport, mode));
      canvas.reset();
      draw();
      CHECK(compare(canvas.pixels().rgba, expected.rgba).worst <= 5);

      settle();
      CHECK_FALSE(state.has_leaving());
      CHECK(renderer.stats().layouts == first.layouts + 1U); // Without the picture of the old one.
    }
    CHECK(state.screen == ui::UiScreen::Controls);
  }
}

// `count` images of `side` pixels in one row, starting with number `first`.
DrawList image_row(int first, int count) {
  DrawList list{.width = 64, .height = 64, .commands = {}};
  for (int i = 0; i < count; ++i) {
    list.commands.emplace_back(
        DrawImageCmd{.key = std::to_string(first + i),
                     .rect = {static_cast<float>(i) * 2.0F, 0.0F, 2.0F, 2.0F}});
  }
  return list;
}

TEST_CASE("Images are uploaded a few per frame, and all are asked for at once",
          "[render][overlay]") {
  context(HeadlessGlApi::Gles30);
  const Canvas canvas(ui::make_solid_image(64, 64, {0, 0, 0, 255}));
  MapImages images;
  for (int i = 0; i < 5; ++i) {
    images.images[std::to_string(i)] = ui::make_solid_image(4, 4, {0, 200, 0, 255});
  }
  GlOverlayRenderer renderer(&images);
  renderer.set_frame(canvas.target(), 0);
  renderer.set_draw_list(image_row(0, 5));
  std::vector<std::uint64_t> uploads;
  for (int frame = 0; frame < 4; ++frame) {
    images.asked = 0;
    renderer.draw({});
    CHECK(images.asked == std::max(0, 5 - 2 * frame));
    uploads.push_back(renderer.stats().texture_uploads);
  }
  CHECK(uploads == std::vector<std::uint64_t>{2, 4, 5, 5});
  const ImageBuffer pixels = canvas.pixels();
  for (std::size_t x = 0; x < 10U; ++x) {
    CHECK(pixels.rgba[x * 4U + 1U] == 200U);
  }
}

TEST_CASE("The image cache keeps its limit and drops what was drawn longest ago",
          "[render][overlay]") {
  context(HeadlessGlApi::Gles30);
  const Canvas canvas(ui::make_solid_image(64, 64, {0, 0, 0, 255}));
  MapImages images;
  // 5.3 MB each with mipmaps: four fit into 24 MB.
  for (int i = 0; i < 6; ++i) {
    images.images[std::to_string(i)] = ui::make_solid_image(1024, 1024, {0, 200, 0, 255});
  }
  GlOverlayRenderer renderer(&images);
  renderer.set_frame(canvas.target(), 0);
  const auto uploads_for = [&](DrawList list) {
    const std::uint64_t before = renderer.stats().texture_uploads;
    renderer.set_draw_list(std::move(list));
    for (int frame = 0; frame < 4; ++frame) {
      renderer.draw({});
    }
    return renderer.stats().texture_uploads - before;
  };
  CHECK(uploads_for(image_row(0, 4)) == 4U);
  CHECK(uploads_for(image_row(1, 3)) == 0U); // Image 0 is the oldest now.
  CHECK(uploads_for(image_row(4, 1)) == 1U);
  CHECK(uploads_for(image_row(1, 4)) == 0U);
  CHECK(uploads_for(image_row(0, 1)) == 1U);
  // More than fits: what does not fit stays a placeholder, and nothing is uploaded again and again.
  CHECK(uploads_for(image_row(0, 6)) <= 4U);
  CHECK(uploads_for(image_row(0, 6)) == 0U);
}

TEST_CASE("Oversized images are skipped without evicting cached textures", "[render][overlay]") {
  context(HeadlessGlApi::Gles30);
  const Canvas canvas(ui::make_solid_image(64, 64, {0, 0, 0, 255}));
  MapImages images;
  images.images["kept"] = ui::make_solid_image(64, 64, {0, 200, 0, 255});
  // 2500x2500 RGBA8 with mipmaps is ~33.3 MB, above kMaxImageBytes (24 MB).
  images.images["huge"] = ui::make_solid_image(2500, 2500, {200, 0, 0, 255});
  GlOverlayRenderer renderer(&images);
  renderer.set_frame(canvas.target(), 0);
  const auto draw_key = [&](const std::string& key) {
    renderer.set_draw_list(
        {.width = 64,
         .height = 64,
         .commands = {DrawImageCmd{
             .key = key, .rect = {0.0F, 0.0F, 8.0F, 8.0F}, .placeholder_rgba = {1, 2, 3, 255}}}});
    renderer.draw({});
  };
  draw_key("kept");
  CHECK(renderer.stats().texture_uploads == 1U);
  draw_key("huge");
  CHECK(renderer.stats().texture_uploads == 1U);
  CHECK(canvas.pixels().rgba[0] == 1U);
  draw_key("kept");
  CHECK(renderer.stats().texture_uploads == 1U); // Still cached, not evicted by "huge".
}

TEST_CASE("Glyphs start over when the atlas is full", "[render][overlay]") {
  context(HeadlessGlApi::Gles30);
  const RgbaImage background = ui::make_solid_image(600, 200, {0, 0, 0, 255});
  Canvas canvas(background);
  GlOverlayRenderer renderer;
  renderer.set_frame(canvas.target(), 0);
  // Sixty sizes of large letters are several times the size of the atlas.
  for (int step = 0; step < 60; ++step) {
    DrawList list{.width = 600, .height = 200, .commands = {}};
    list.commands.emplace_back(DrawTextCmd{.text = "Spectrae",
                                           .x = 4.0F,
                                           .y = 4.0F,
                                           .color_rgba = kWhite,
                                           .density = 6.0F + static_cast<float>(step) * 0.02F});
    renderer.set_draw_list(list);
    canvas.reset();
    renderer.draw({});
    if (step % 10 == 9) {
      INFO("step " << step);
      RgbaImage expected = background;
      ui::rasterize_draw_list(expected, list);
      CHECK(compare(canvas.pixels().rgba, expected.rgba).worst <= 1);
    }
  }
}

TEST_CASE("Atlas overflow is reported instead of silently dropped", "[render][overlay]") {
  context(HeadlessGlApi::Gles30);
  const Canvas canvas(ui::make_solid_image(600, 200, {0, 0, 0, 255}));
  GlOverlayRenderer renderer;
  renderer.set_frame(canvas.target(), 0);
  DrawList list{.width = 600, .height = 200, .commands = {}};
  // Many distinct sizes of large text in a single draw list exceed the 2048x2048 atlas.
  for (int i = 0; i < 120; ++i) {
    list.commands.emplace_back(DrawTextCmd{.text = "SpectraeGlyphAtlasOverflow",
                                           .x = 0.0F,
                                           .y = 0.0F,
                                           .color_rgba = kWhite,
                                           .density = 5.0F + static_cast<float>(i) * 0.05F});
  }
  renderer.set_draw_list(list);
  renderer.draw({});
  CHECK(renderer.stats().atlas_overflows == 1U);
}

TEST_CASE("A renderer built after the context was lost draws the same", "[render][overlay]") {
  ui::UiState state;
  state.screen = ui::UiScreen::Library;
  const ui::Viewport viewport{"small", 640, 360, 1.0F, false};
  const RgbaImage background = ui::make_test_pattern(viewport.width, viewport.height);
  const auto draw = [&](GlOverlayRenderer& renderer) {
    const Canvas canvas(background);
    renderer.set_frame(canvas.target(), 7);
    renderer.render_overlay(state, ui::compute_layout(state, viewport, ui::InputMode::Touch));
    return canvas.pixels().rgba;
  };

  // Contexts share no objects, so to the renderer the second one is a context made after a loss.
  // Both live until exit: destroying one closes the display that every context here uses.
  static HeadlessEglContext lost;
  auto renderer = std::make_unique<GlOverlayRenderer>();
  const std::vector<std::uint8_t> before = draw(*renderer);
  // SDL makes the new context current before the host hears about it, so the old renderer is
  // destroyed there.
  static HeadlessEglContext fresh;
  renderer.reset();
  while (glGetError() != GL_NO_ERROR) { // The new context does not know the old program.
  }
  renderer = std::make_unique<GlOverlayRenderer>();
  CHECK(draw(*renderer) == before);
  CHECK(glGetError() == GL_NO_ERROR);
}

TEST_CASE("The overlay leaves the GL state the engines and the compositor expect",
          "[render][overlay]") {
  context(GENERATE(HeadlessGlApi::Gles30, HeadlessGlApi::GlCore33));
  MapImages images;
  images.images["large"] = picture(40, 30);
  // Dirty state from an engine, and a target without alpha of its own.
  GLuint sampler = 0;
  glGenSamplers(1, &sampler);
  glSamplerParameteri(sampler, GL_TEXTURE_WRAP_S, GL_REPEAT);
  const DrawList list = every_command();
  const Canvas canvas(ui::make_solid_image(list.width, list.height, {40, 40, 40, 77}));
  GlOverlayRenderer renderer(&images);
  renderer.set_frame(canvas.target(), 0);
  renderer.set_draw_list(list);
  glBindSampler(0, sampler);
  glBindSampler(1, sampler);
  glEnable(GL_SCISSOR_TEST);
  glScissor(0, 0, 1, 1);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, 3);
  renderer.draw({});

  const ImageBuffer pixels = canvas.pixels();
  CHECK(pixels.has_nonzero_variance());
  bool alpha_kept = true;
  for (std::size_t i = 3; i < pixels.rgba.size(); i += 4U) {
    alpha_kept = alpha_kept && pixels.rgba[i] == 77U;
  }
  CHECK(alpha_kept);

  const auto value = [](GLenum name) {
    GLint out = -1;
    glGetIntegerv(name, &out);
    return out;
  };
  CHECK(glIsEnabled(GL_BLEND) == GL_FALSE);
  CHECK(glIsEnabled(GL_SCISSOR_TEST) == GL_FALSE);
  CHECK(value(GL_CURRENT_PROGRAM) == 0);
  CHECK(value(GL_VERTEX_ARRAY_BINDING) == 0);
  CHECK(value(GL_ARRAY_BUFFER_BINDING) == 0);
  CHECK(value(GL_UNPACK_ALIGNMENT) == 4);
  CHECK(value(GL_UNPACK_ROW_LENGTH) == 0);
  CHECK(value(GL_ACTIVE_TEXTURE) == GL_TEXTURE0);
  CHECK(value(GL_TEXTURE_BINDING_2D) == 0);
  glDeleteSamplers(1, &sampler);
  CHECK(glGetError() == GL_NO_ERROR);
}

} // namespace
} // namespace spectrae
