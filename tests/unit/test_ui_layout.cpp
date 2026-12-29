#include "ui/layout.hpp"
#include "ui/layout_lint.hpp"
#include "ui/long_text.hpp"
#include "ui/scene_registry.hpp"
#include "ui/software_raster.hpp"
#include "ui/ui_state.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace spectrae {
namespace {

using ui::ColorRgba;
using ui::DPadKey;
using ui::FocusLink;
using ui::InputMode;
using ui::LayoutResult;
using ui::LintReport;
using ui::LintRule;
using ui::SceneEvaluation;
using ui::SceneSpec;
using ui::UiScreen;
using ui::UiState;
using ui::Viewport;
using ui::WidgetBox;

// The commands of one kind, in draw order.
template <typename Cmd> std::vector<Cmd> commands_of(const ui::DrawList& list) {
  std::vector<Cmd> found;
  for (const ui::DrawCmd& command : list.commands) {
    if (const Cmd* cmd = std::get_if<Cmd>(&command)) {
      found.push_back(*cmd);
    }
  }
  return found;
}

std::vector<ui::VisualItem> numbered_visuals(std::size_t count, const std::string& prefix) {
  std::vector<ui::VisualItem> visuals;
  for (std::size_t i = 0; i < count; ++i) {
    visuals.push_back({.id = std::to_string(i), .title = prefix + std::to_string(i)});
  }
  return visuals;
}

UiState library_state(std::vector<ui::VisualItem> visuals) {
  UiState state{.screen = UiScreen::Library};
  state.visual_id = visuals.front().id;
  state.title = visuals.front().title;
  state.visuals = std::move(visuals);
  return state;
}

LayoutResult make_valid_layout(Viewport vp, InputMode mode) {
  const UiState state{
      .screen = UiScreen::Controls,
      .visual_id = "a",
      .title = "Test Preset",
      .seconds_left = 20,
      .audio_source_label = "AUDIO: TEST",
      .focused_id = "prev",
  };
  return ui::compute_layout(state, vp, mode);
}

const WidgetBox* find_widget_ptr(const LayoutResult& layout, std::string_view id) {
  for (const WidgetBox& w : layout.widgets) {
    if (w.id == id) {
      return &w;
    }
  }
  return nullptr;
}

bool has_rule(const LintReport& report, LintRule rule) {
  return std::any_of(report.violations.begin(), report.violations.end(),
                     [rule](const ui::LintViolation& v) { return v.rule == rule; });
}

TEST_CASE("All registered gallery scenes pass every lint across desktop, mobile, and TV",
          "[ui][gallery][lint]") {
  const std::vector<SceneSpec> scenes = ui::default_scenes();
  const std::vector<Viewport> viewports = ui::default_viewports();
  REQUIRE(scenes.size() == 70);
  REQUIRE(viewports.size() == 9);

  for (const SceneSpec& scene : scenes) {
    for (const Viewport& vp : viewports) {
      INFO("scene=" << scene.id << " viewport=" << vp.name);
      const SceneEvaluation eval = ui::evaluate_scene(scene, vp);
      CHECK(eval.lint.text_overflow_ok);
      CHECK(eval.lint.tv_overscan_ok);
      CHECK(eval.lint.focus_reachability_ok);
      CHECK(eval.lint.touch_target_size_ok);
      CHECK(eval.lint.contrast_ratio_ok);
      CHECK(eval.lint.passed());
      if (!scene.state.has_content()) {
        continue;
      }
      CHECK_FALSE(eval.layout.widgets.empty());
      CHECK_FALSE(commands_of<ui::DrawRectCmd>(eval.layout.draw_list).empty());
      CHECK_FALSE(commands_of<ui::DrawTextCmd>(eval.layout.draw_list).empty());
    }
  }
}

TEST_CASE("Hidden overlay produces empty widget and draw lists", "[ui][layout]") {
  UiState state;
  state.screen = UiScreen::None;
  const LayoutResult layout = ui::compute_layout(state, ui::desktop_viewport(), InputMode::Pointer);
  CHECK(layout.widgets.empty());
  CHECK(layout.focus_links.empty());
  CHECK(layout.draw_list.commands.empty());
  CHECK(ui::lint_layout(layout).passed());
}

TEST_CASE("Lint detects text overflow", "[ui][lint]") {
  LayoutResult layout = make_valid_layout(ui::desktop_viewport(), InputMode::Pointer);
  REQUIRE(ui::lint_layout(layout).passed());

  for (WidgetBox& w : layout.widgets) {
    if (w.id == "preset_title") {
      w.text_width_px = w.available_text_width_px + 1.0F;
    }
  }
  const LintReport report = ui::lint_layout(layout);
  CHECK_FALSE(report.passed());
  CHECK_FALSE(report.text_overflow_ok);
  CHECK(has_rule(report, LintRule::TextOverflow));
}

TEST_CASE("Lint detects TV overscan 5 percent safe-area breaches", "[ui][lint]") {
  LayoutResult layout = make_valid_layout(ui::tv_viewport(), InputMode::DPad);
  REQUIRE(ui::lint_layout(layout).passed());

  // 5% of 1920 = 96px. Place preset_title at x = 95px.
  for (WidgetBox& w : layout.widgets) {
    if (w.id == "preset_title") {
      w.rect.x = 95.0F;
    }
  }
  const LintReport left_breach = ui::lint_layout(layout);
  CHECK_FALSE(left_breach.tv_overscan_ok);
  CHECK(has_rule(left_breach, LintRule::TvOverscanSafeArea));

  // 95% of 1080 = 1026px. Push transport_dock bottom past 1026px.
  LayoutResult bottom_layout = make_valid_layout(ui::tv_viewport(), InputMode::DPad);
  for (WidgetBox& w : bottom_layout.widgets) {
    if (w.id == "transport_dock") {
      w.rect.y = 1080.0F - w.rect.h - 40.0F;
    }
  }
  const LintReport bottom_breach = ui::lint_layout(bottom_layout);
  CHECK_FALSE(bottom_breach.tv_overscan_ok);
  CHECK(has_rule(bottom_breach, LintRule::TvOverscanSafeArea));
}

TEST_CASE("Lint detects unreachable D-pad focus nodes and invalid focused_id", "[ui][lint]") {
  LayoutResult layout = make_valid_layout(ui::tv_viewport(), InputMode::DPad);
  REQUIRE(ui::lint_layout(layout).passed());

  // Add an isolated focusable widget with no incoming links.
  layout.widgets.push_back(WidgetBox{
      .id = "orphan_btn",
      .label = "ORPHAN",
      .rect = {200.0F, 300.0F, 220.0F, 80.0F},
      .fg_rgba = {248, 250, 252, 255},
      .bg_rgba = {30, 41, 59, 255},
      .focusable = true,
      .touch_target = true,
      .text_width_px = 100.0F,
      .available_text_width_px = 200.0F,
  });
  const LintReport orphan_report = ui::lint_layout(layout);
  CHECK_FALSE(orphan_report.focus_reachability_ok);
  CHECK(has_rule(orphan_report, LintRule::FocusReachability));

  // Also fail when focused_id points to a non-existent or non-focusable widget.
  LayoutResult bad_focus = make_valid_layout(ui::tv_viewport(), InputMode::DPad);
  bad_focus.focused_id = "preset_title"; // Non-focusable label.
  const LintReport bad_focus_report = ui::lint_layout(bad_focus);
  CHECK_FALSE(bad_focus_report.focus_reachability_ok);
  CHECK(has_rule(bad_focus_report, LintRule::FocusReachability));
}

TEST_CASE("Lint detects touch targets smaller than 48dp on Touch mode", "[ui][lint]") {
  LayoutResult layout = make_valid_layout(ui::mobile_viewport(), InputMode::Touch);
  REQUIRE(ui::lint_layout(layout).passed());

  // At density_scale 3.0, 48dp = 144px; 143px = 47.67dp must fail.
  for (WidgetBox& w : layout.widgets) {
    if (w.id == "next") {
      w.rect.h = 143.0F;
    }
  }
  const LintReport report = ui::lint_layout(layout);
  CHECK_FALSE(report.touch_target_size_ok);
  CHECK(has_rule(report, LintRule::TouchTargetSize));
}

TEST_CASE("Lint computes exact WCAG 2.1 contrast and flags ratios below 4.5:1", "[ui][lint]") {
  CHECK(ui::contrast_ratio({255, 255, 255, 255}, {0, 0, 0, 255}) == Catch::Approx(21.0F));
  CHECK(ui::contrast_ratio({128, 128, 128, 255}, {128, 128, 128, 255}) == Catch::Approx(1.0F));

  // WCAG 2.1 mid-grey boundary on white: #767676 >= 4.5:1 passes, #777777 < 4.5:1 fails.
  const ColorRgba white{255, 255, 255, 255};
  const ColorRgba grey_pass{0x76, 0x76, 0x76, 255};
  const ColorRgba grey_fail{0x77, 0x77, 0x77, 255};
  CHECK(ui::contrast_ratio(grey_pass, white) >= 4.5F);
  CHECK(ui::contrast_ratio(grey_fail, white) < 4.5F);

  LayoutResult pass_layout = make_valid_layout(ui::desktop_viewport(), InputMode::Pointer);
  for (WidgetBox& w : pass_layout.widgets) {
    if (w.id == "preset_title") {
      w.fg_rgba = grey_pass;
      w.bg_rgba = white;
    }
  }
  CHECK(ui::lint_layout(pass_layout).contrast_ratio_ok);

  LayoutResult fail_layout = make_valid_layout(ui::desktop_viewport(), InputMode::Pointer);
  for (WidgetBox& w : fail_layout.widgets) {
    if (w.id == "preset_title") {
      w.fg_rgba = grey_fail;
      w.bg_rgba = white;
    }
  }
  const LintReport grey_fail_report = ui::lint_layout(fail_layout);
  CHECK_FALSE(grey_fail_report.contrast_ratio_ok);
  CHECK(has_rule(grey_fail_report, LintRule::ContrastRatio));

  LayoutResult layout = make_valid_layout(ui::desktop_viewport(), InputMode::Pointer);
  REQUIRE(ui::lint_layout(layout).passed());

  for (WidgetBox& w : layout.widgets) {
    if (w.id == "preset_title") {
      w.fg_rgba = {110, 118, 129, 255};
      w.bg_rgba = {48, 54, 61, 255};
    }
  }
  const LintReport report = ui::lint_layout(layout);
  CHECK_FALSE(report.contrast_ratio_ok);
  CHECK(has_rule(report, LintRule::ContrastRatio));
}

TEST_CASE("Portrait mobile DPad layout connects the dock rows and library cards",
          "[ui][dpad][lint]") {
  const LayoutResult closed = make_valid_layout(ui::mobile_viewport(), InputMode::DPad);
  const LintReport closed_report = ui::lint_layout(closed);
  CHECK(closed_report.focus_reachability_ok);
  CHECK(closed_report.passed());

  const std::array<DPadKey, 3> grid_seq{DPadKey::Down, DPadKey::Right, DPadKey::Up};
  CHECK(ui::apply_dpad_sequence(closed, "prev", grid_seq) == "play_pause_lock");

  const UiState library = library_state(numbered_visuals(4, "Preset "));
  const LayoutResult open = ui::compute_layout(library, ui::mobile_viewport(), InputMode::DPad);
  const LintReport open_report = ui::lint_layout(open);
  CHECK(open_report.focus_reachability_ok);
  CHECK(open_report.passed());

  const std::array<DPadKey, 1> up_key{DPadKey::Up};
  const std::array<DPadKey, 1> right_key{DPadKey::Right};
  CHECK(open.focused_id == "library_card_0");
  CHECK(ui::apply_dpad_sequence(open, "library_card_0", right_key) == "library_card_1");
  CHECK(ui::apply_dpad_sequence(open, "library_card_2", up_key) == "library_card_0");
  const std::array<DPadKey, 1> back_key{DPadKey::Back};
  CHECK(ui::apply_dpad_sequence(open, "library_card_1", back_key) == "close");

  LayoutResult broken = closed;
  broken.widgets.push_back(WidgetBox{
      .id = "orphan_mobile_btn",
      .label = "ORPHAN",
      .rect = {100.0F, 500.0F, 240.0F, 150.0F},
      .fg_rgba = {248, 250, 252, 255},
      .bg_rgba = {30, 41, 59, 255},
      .focusable = true,
      .touch_target = true,
      .text_width_px = 100.0F,
      .available_text_width_px = 200.0F,
  });
  const LintReport broken_report = ui::lint_layout(broken);
  CHECK_FALSE(broken_report.focus_reachability_ok);
  CHECK(has_rule(broken_report, LintRule::FocusReachability));
}

TEST_CASE("Scripted D-pad sequence moves focus across controls and library cards", "[ui][dpad]") {
  const std::vector<SceneSpec> scenes = ui::default_scenes();
  const auto it = std::find_if(scenes.begin(), scenes.end(),
                               [](const SceneSpec& s) { return s.id == "tv_dpad_focused"; });
  REQUIRE(it != scenes.end());

  const SceneEvaluation eval = ui::evaluate_scene(*it, ui::tv_viewport());
  CHECK(eval.layout.focused_id == "next");
  REQUIRE(eval.focus_chain.size() == 4);
  CHECK(eval.focus_chain[0] == "next");            // docs/ui/spec.md: the first focus on TV.
  CHECK(eval.focus_chain[1] == "play_pause_lock"); // Previous, Stay, Next, as everywhere.
  CHECK(eval.focus_chain[2] == "next");
  CHECK(eval.focus_chain[3] == "next");

  // Wrapping left from the first button lands on the last one.
  const std::array<DPadKey, 1> left_key{DPadKey::Left};
  CHECK(ui::apply_dpad_sequence(eval.layout, "hide", left_key) == "mood");

  // On a phone with a remote, Down walks from close -> chip -> cards, Right moves across columns,
  // and Back returns to close.
  const auto library_it = std::find_if(scenes.begin(), scenes.end(), [](const SceneSpec& s) {
    return s.id == "library_first_page";
  });
  REQUIRE(library_it != scenes.end());
  const LayoutResult library_layout =
      ui::compute_layout(library_it->state, ui::mobile_viewport(), InputMode::DPad);
  const std::array<DPadKey, 1> down{DPadKey::Down};
  const std::array<DPadKey, 1> up{DPadKey::Up};
  const std::array<DPadKey, 1> right{DPadKey::Right};
  const std::array<DPadKey, 1> back{DPadKey::Back};
  CHECK(ui::apply_dpad_sequence(library_layout, "close", down) == "library_chip_all");
  CHECK(ui::apply_dpad_sequence(library_layout, "library_chip_all", right) == "library_chip_liked");
  CHECK(ui::apply_dpad_sequence(library_layout, "library_chip_all", up) == "close");
  CHECK(ui::apply_dpad_sequence(library_layout, "library_chip_all", down) == "library_card_0");
  CHECK(ui::apply_dpad_sequence(library_layout, "library_card_0", right) == "library_card_1");
  CHECK(ui::apply_dpad_sequence(library_layout, "library_card_1", back) == "close");
}

TEST_CASE("Software rasterizer renders deterministic non-flat frames", "[ui][raster]") {
  const std::vector<SceneSpec> scenes = ui::default_scenes();
  const SceneEvaluation eval = ui::evaluate_scene(scenes.front(), ui::desktop_viewport());

  const ui::RgbaImage background = ui::make_test_pattern(1280, 720);
  const ui::RgbaImage frame_a = ui::render_gallery_frame(background, eval.layout);
  const ui::RgbaImage frame_b = ui::render_gallery_frame(background, eval.layout);

  REQUIRE(frame_a.width == 1280);
  REQUIRE(frame_a.height == 720);
  REQUIRE(frame_a.rgba.size() == std::size_t{1280} * 720 * 4U);
  CHECK(frame_a.rgba == frame_b.rgba);

  bool any_diff = false;
  for (std::size_t i = 4; i < frame_a.rgba.size(); i += 4) {
    if (frame_a.rgba[i] != frame_a.rgba[0] || frame_a.rgba[i + 1] != frame_a.rgba[1] ||
        frame_a.rgba[i + 2] != frame_a.rgba[2]) {
      any_diff = true;
      break;
    }
  }
  CHECK(any_diff);
}

TEST_CASE("fullscreen_pure draws no controls on desktop, mobile, and TV",
          "[ui][gallery][overlay]") {
  CHECK_FALSE(UiState{}.has_content());
  CHECK(UiState{}.fullscreen);

  const std::vector<SceneSpec> scenes = ui::default_scenes();
  const auto it = std::find_if(scenes.begin(), scenes.end(),
                               [](const SceneSpec& s) { return s.id == "fullscreen_pure"; });
  REQUIRE(it != scenes.end());

  for (const Viewport& vp : ui::default_viewports()) {
    INFO("viewport=" << vp.name);
    const SceneEvaluation eval = ui::evaluate_scene(*it, vp);
    CHECK(eval.layout.widgets.empty());
    CHECK(eval.layout.focus_links.empty());
    CHECK(eval.layout.draw_list.commands.empty());
    CHECK(eval.focus_chain.empty());
    CHECK(eval.lint.violations.empty());
  }
}

TEST_CASE("OverlayAutoHide runs out after the timeout without input", "[ui][overlay]") {
  ui::OverlayAutoHide timer;
  CHECK(timer.timeout_seconds() == 5.0);
  CHECK_FALSE(timer.tick(4.0, false));
  CHECK_FALSE(timer.tick(0.5, false));
  timer.restart();
  CHECK_FALSE(timer.tick(4.5, false));
  CHECK_FALSE(timer.tick(60.0, true)); // Paused time does not count,
  CHECK(timer.tick(0.5, false));       // and the rest goes on afterwards.

  timer.restart();
  timer.set_timeout(ui::OverlayAutoHide::kTvTimeoutSeconds);
  CHECK_FALSE(timer.tick(7.9, false));
  CHECK(timer.tick(0.2, false));
}

TEST_CASE("OverlayAutoHide ignores negative and NaN time", "[ui][overlay]") {
  ui::OverlayAutoHide timer;
  CHECK_FALSE(timer.tick(4.5, false));
  CHECK_FALSE(timer.tick(-10.0, false));
  CHECK_FALSE(timer.tick(std::numeric_limits<double>::quiet_NaN(), false));
  CHECK(timer.tick(0.5, false));
}

TEST_CASE("the countdown shows whole seconds, and minutes above 90 s", "[ui][overlay]") {
  const auto text = [](double left) { return ui::countdown_text(ui::countdown_seconds(left)); };
  CHECK(text(0.0) == "0 s");
  CHECK(text(12.1) == "13 s");
  CHECK(text(13.0) == "13 s");
  CHECK(text(90.0) == "90 s");
  CHECK(text(90.5) == "2 min");
  CHECK(text(300.0) == "5 min");
  CHECK(ui::countdown_seconds(241.0) == ui::countdown_seconds(299.0));
}

TEST_CASE("only the first run and the TV library cover the visual", "[ui][overlay]") {
  using ui::covers_visual;
  using ui::UiScreen;
  const Viewport phone = ui::mobile_viewport();
  for (const Viewport& vp : ui::default_viewports()) {
    INFO("viewport=" << vp.name);
    for (std::size_t i = 0; i < ui::kUiScreenCount; ++i) {
      const auto screen = static_cast<UiScreen>(i);
      CHECK(covers_visual(screen, vp) ==
            (screen == UiScreen::FirstRun || (screen == UiScreen::Library && vp.is_tv)));
    }
  }

  // What the host skips is really hidden: every pixel of the overlay is opaque.
  for (const auto& [screen, vp] :
       {std::pair{UiScreen::FirstRun, phone}, std::pair{UiScreen::Library, ui::tv_viewport()}}) {
    ui::RgbaImage image = ui::make_solid_image(vp.width, vp.height, {0, 0, 0, 0});
    const UiState state{.screen = screen};
    ui::SoftwareOverlayRenderer(image).render_overlay(
        state, ui::compute_layout(state, vp, InputMode::Touch));
    bool opaque = true;
    for (std::size_t i = 3; i < image.rgba.size(); i += 4) {
      opaque = opaque && image.rgba[i] == 255U;
    }
    CHECK(opaque);
  }
}

TEST_CASE("every sheet hides the controls and can be closed", "[ui][layout][lint]") {
  using ui::UiScreen;
  for (const UiScreen screen :
       {UiScreen::Library, UiScreen::Mood, UiScreen::Settings, UiScreen::FirstRun,
        UiScreen::NoSound, UiScreen::SoundSource, UiScreen::About, UiScreen::License}) {
    for (const Viewport& vp : ui::default_viewports()) {
      const LayoutResult layout =
          ui::compute_layout(UiState{.screen = screen}, vp, ui::default_input_mode(vp));
      INFO("viewport=" << vp.name << " screen=" << static_cast<int>(screen));
      CHECK(ui::lint_layout(layout).passed());
      const auto has = [&layout](std::string_view id) {
        return std::any_of(layout.widgets.begin(), layout.widgets.end(),
                           [id](const WidgetBox& w) { return w.id == id; });
      };
      if (screen == UiScreen::FirstRun) {
        CHECK(has("allow_and_start"));
        CHECK(has("skip_flashing"));
        CHECK_FALSE(has("close"));
      } else if (screen == UiScreen::NoSound) {
        CHECK(has("got_it"));
        CHECK_FALSE(has("close"));
      } else if (screen == UiScreen::Library && vp.is_tv) {
        CHECK_FALSE(has("close")); // Back leaves the TV library.
      } else {
        CHECK(has("close"));
      }
      CHECK_FALSE(has("transport_dock"));
      CHECK_FALSE(has("next"));
    }
  }
}

TEST_CASE("first-run and no-sound screens match platform controls and copy", "[ui][layout][lint]") {
  const auto has_widget = [](const LayoutResult& layout, std::string_view id) {
    return std::any_of(layout.widgets.begin(), layout.widgets.end(),
                       [id](const WidgetBox& w) { return w.id == id; });
  };
  const auto widget_label = [](const LayoutResult& layout, std::string_view id) {
    const auto it = std::find_if(layout.widgets.begin(), layout.widgets.end(),
                                 [id](const WidgetBox& w) { return w.id == id; });
    return it == layout.widgets.end() ? std::string{} : it->label;
  };

  // Desktop first run: warning, switch, and Start only.
  const LayoutResult desktop_fr = ui::compute_layout(UiState{.screen = UiScreen::FirstRun},
                                                     ui::desktop_viewport(), InputMode::Pointer);
  CHECK(ui::lint_layout(desktop_fr).passed());
  CHECK(widget_label(desktop_fr, "allow_and_start") == "Start");
  CHECK_FALSE(has_widget(desktop_fr, "demo_beat"));
  CHECK(has_widget(desktop_fr, "skip_flashing"));
  CHECK(desktop_fr.initial_focus_id == "allow_and_start");

  // Phone and TV first run: Allow and start (initial focus) and Try it with a demo beat.
  for (const Viewport& vp : {ui::mobile_viewport(), ui::tv_viewport()}) {
    const LayoutResult fr =
        ui::compute_layout(UiState{.screen = UiScreen::FirstRun}, vp, ui::default_input_mode(vp));
    INFO("viewport=" << vp.name);
    CHECK(ui::lint_layout(fr).passed());
    CHECK(widget_label(fr, "allow_and_start") == "Allow and start");
    CHECK(widget_label(fr, "demo_beat") == "Try it with a demo beat");
    CHECK(fr.initial_focus_id == "allow_and_start");
    // A button too, but not the orange one.
    const auto background = [&fr](std::string_view id) {
      for (const WidgetBox& w : fr.widgets) {
        if (w.id == id) {
          return w.bg_rgba;
        }
      }
      return ui::ColorRgba{};
    };
    const ui::UiTheme theme = ui::default_dark_theme();
    CHECK(background("demo_beat").a == theme.raised.a);
    CHECK(background("demo_beat").g == theme.raised.g);
    if (!vp.is_tv) { // On TV the focused one is white.
      CHECK(background("allow_and_start").g == theme.accent.g);
    }
  }

  // No sound yet: Use microphone only with a microphone, replaced by Allow access when permission
  // is missing.
  const LayoutResult phone_ns =
      ui::compute_layout(UiState{.screen = UiScreen::NoSound, .microphone_supported = true},
                         ui::mobile_viewport(), InputMode::Touch);
  CHECK(ui::lint_layout(phone_ns).passed());
  CHECK(has_widget(phone_ns, "use_microphone"));
  CHECK(has_widget(phone_ns, "got_it"));
  CHECK_FALSE(has_widget(phone_ns, "allow_access"));

  const LayoutResult tv_ns =
      ui::compute_layout(UiState{.screen = UiScreen::NoSound}, ui::tv_viewport(), InputMode::DPad);
  CHECK(ui::lint_layout(tv_ns).passed());
  CHECK_FALSE(has_widget(tv_ns, "use_microphone"));
  CHECK(has_widget(tv_ns, "got_it"));

  for (const Viewport& vp : {ui::mobile_viewport(), ui::tv_viewport()}) {
    const LayoutResult missing =
        ui::compute_layout(UiState{.screen = UiScreen::NoSound, .audio_permission_missing = true},
                           vp, ui::default_input_mode(vp));
    INFO("viewport=" << vp.name);
    CHECK(ui::lint_layout(missing).passed());
    CHECK(has_widget(missing, "allow_access"));
    CHECK(has_widget(missing, "got_it"));
    CHECK_FALSE(has_widget(missing, "use_microphone"));
    CHECK(missing.initial_focus_id == "allow_access");
  }
}

TEST_CASE("every message fits on every screen, and Hidden and Restored offer Undo",
          "[ui][layout][lint]") {
  using ui::UiMessage;
  std::vector<Viewport> viewports{{"narrow", 960, 2100, 3.0F, false}};
  for (const Viewport& vp : ui::default_viewports()) {
    viewports.push_back(vp);
  }
  for (const UiMessage message :
       {UiMessage::Liked, UiMessage::Unliked, UiMessage::Hidden, UiMessage::LikedPoolEmpty,
        UiMessage::MoodPoolEmpty, UiMessage::FirstRunHint, UiMessage::Restored}) {
    for (const Viewport& vp : viewports) {
      const InputMode mode = ui::default_input_mode(vp);
      UiState state{.message = message};
      if (message == UiMessage::Restored) {
        state.custom_message = "Restored 1234 visuals";
      } else if (message == UiMessage::Hidden) {
        state.custom_message = "Hidden: molten glass wrap";
      }
      const LayoutResult layout = ui::compute_layout(state, vp, mode);
      INFO("viewport=" << vp.name << " message=" << ui::message_text(state, mode));
      CHECK(ui::lint_layout(layout).passed());
      REQUIRE(layout.widgets.size() == (ui::offers_undo(message) ? 3U : 2U));
      CHECK(layout.widgets[1].label == ui::message_text(state, mode));
    }
  }
  CHECK(ui::message_text(UiMessage::FirstRunHint, InputMode::Pointer, ui::Language::English) ==
        "Click for controls");
}

TEST_CASE("A custom UiTheme restyles layout and software rendering", "[ui][theme][raster]") {
  const Viewport vp = ui::desktop_viewport();
  const UiState state = ui::default_scenes().front().state;

  ui::UiTheme theme = ui::default_dark_theme();
  theme.pane = {255, 0, 255, 255};
  theme.ink = {0, 255, 0, 255};
  theme.radius_dock = 0.0F; // A remote on a desktop screen gets the wide dock.
  theme.focus_ring_width = 4.0F;

  const LayoutResult dark = ui::compute_layout(state, vp, InputMode::DPad);
  const LayoutResult custom = ui::compute_layout(state, vp, InputMode::DPad, theme);

  // Same geometry, different style.
  REQUIRE(custom.widgets.size() == dark.widgets.size());
  for (std::size_t i = 0; i < custom.widgets.size(); ++i) {
    CHECK(custom.widgets[i].id == dark.widgets[i].id);
    CHECK(custom.widgets[i].rect.x == dark.widgets[i].rect.x);
    CHECK(custom.widgets[i].rect.y == dark.widgets[i].rect.y);
    CHECK(custom.widgets[i].rect.w == dark.widgets[i].rect.w);
    CHECK(custom.widgets[i].rect.h == dark.widgets[i].rect.h);
  }
  REQUIRE(custom.widgets.front().id == "transport_dock");
  CHECK(custom.widgets.front().corner_radius == 0.0F);
  CHECK(custom.widgets.front().bg_rgba.g == 0);
  const std::vector<ui::DrawRectCmd> rects = commands_of<ui::DrawRectCmd>(custom.draw_list);
  CHECK(std::any_of(rects.begin(), rects.end(), [](const ui::DrawRectCmd& r) {
    return r.is_focus_ring && r.border_width == 4.0F && r.border_rgba.g == 255 &&
           r.border_rgba.r == 0;
  }));

  const ui::RgbaImage background = ui::make_test_pattern(vp.width, vp.height);
  ui::RgbaImage dark_frame = background;
  ui::RgbaImage custom_frame = background;
  ui::SoftwareOverlayRenderer dark_renderer(dark_frame);
  ui::SoftwareOverlayRenderer custom_renderer(custom_frame);
  ui::IUiOverlayRenderer& renderer = custom_renderer;
  dark_renderer.render_overlay(state, dark);
  renderer.render_overlay(state, custom);
  const ui::AnimationValues playing{.change_progress = state.ring_progress};
  CHECK(dark_frame.rgba == ui::render_gallery_frame(background, dark, playing).rgba);
  CHECK(custom_frame.rgba == ui::render_gallery_frame(background, custom, playing).rgba);
  CHECK(custom_frame.rgba != dark_frame.rgba);

  // A hidden overlay leaves the visualizer frame untouched.
  const ui::RgbaImage before = custom_frame;
  renderer.render_overlay(UiState{}, custom);
  CHECK(custom_frame.rgba == before.rgba);
}

TEST_CASE("Software rasterizer preserves premultiplied Porter-Duff alpha on transparent targets",
          "[ui][raster]") {
  const ColorRgba panel{15, 23, 42, 236};
  const ColorRgba card{30, 41, 59, 240};
  const ColorRgba bg{120, 180, 210, 255};

  ui::RgbaImage transparent = ui::make_solid_image(16, 16, {0, 0, 0, 0});
  ui::RgbaImage opaque = ui::make_solid_image(16, 16, bg);

  const ui::DrawRectCmd panel_cmd{
      .rect = {0.0F, 0.0F, 16.0F, 16.0F},
      .fill_rgba = panel,
      .border_rgba = {0, 0, 0, 0},
      .border_width = 0.0F,
      .corner_radius = 0.0F,
      .is_focus_ring = false,
  };
  const ui::DrawRectCmd card_cmd{
      .rect = {4.0F, 4.0F, 8.0F, 8.0F},
      .fill_rgba = card,
      .border_rgba = {0, 0, 0, 0},
      .border_width = 0.0F,
      .corner_radius = 0.0F,
      .is_focus_ring = false,
  };

  ui::draw_rect_cmd(transparent, panel_cmd);
  ui::draw_rect_cmd(opaque, panel_cmd);

  // Single translucent layer over transparent keeps its true alpha (236) and premultiplied RGB.
  const std::size_t edge_idx = (std::size_t{1} * 16 + 1) * 4U;
  CHECK(transparent.rgba[edge_idx + 3] == panel.a);
  CHECK(transparent.rgba[edge_idx + 0] == (panel.r * panel.a + 127U) / 255U);
  CHECK(transparent.rgba[edge_idx + 1] == (panel.g * panel.a + 127U) / 255U);
  CHECK(transparent.rgba[edge_idx + 2] == (panel.b * panel.a + 127U) / 255U);
  CHECK(opaque.rgba[edge_idx + 3] == 255U);

  // Stack a second translucent layer on top and verify GL premultiplied source-over matches direct
  // rasterization onto the opaque background.
  ui::draw_rect_cmd(transparent, card_cmd);
  ui::draw_rect_cmd(opaque, card_cmd);

  const auto composite_pm_over = [](const ui::RgbaImage& layer, std::size_t idx, ColorRgba under) {
    const std::uint32_t inv_a = 255U - layer.rgba[idx + 3];
    return std::array<std::uint8_t, 3>{
        static_cast<std::uint8_t>(
            std::min<std::uint32_t>(255U, layer.rgba[idx + 0] + (under.r * inv_a + 127U) / 255U)),
        static_cast<std::uint8_t>(
            std::min<std::uint32_t>(255U, layer.rgba[idx + 1] + (under.g * inv_a + 127U) / 255U)),
        static_cast<std::uint8_t>(
            std::min<std::uint32_t>(255U, layer.rgba[idx + 2] + (under.b * inv_a + 127U) / 255U)),
    };
  };

  const std::size_t center_idx = (std::size_t{8} * 16 + 8) * 4U;
  CHECK(transparent.rgba[center_idx + 3] > panel.a);
  CHECK(transparent.rgba[center_idx + 3] < 255U);
  CHECK(opaque.rgba[center_idx + 3] == 255U);

  for (const std::size_t idx : {edge_idx, center_idx}) {
    const std::array<std::uint8_t, 3> gl_blended = composite_pm_over(transparent, idx, bg);
    for (std::size_t c = 0; c < 3; ++c) {
      const int diff = static_cast<int>(gl_blended[c]) - static_cast<int>(opaque.rgba[idx + c]);
      CHECK(std::abs(diff) <= 1);
    }
  }
}

TEST_CASE("Library virtualizes 2-column grid, shows counts, badges, and clips cleanly",
          "[ui][layout][raster][lint]") {
  std::vector<ui::VisualItem> presets = numbered_visuals(36, "Preset Card ");
  presets[0].liked = true;
  presets[0].mood = core::Mood::Calm;
  presets[1].mood = core::Mood::Wild;
  presets[1].flashing = true;
  presets[2].author = "Some Author";

  for (const Viewport& vp : ui::default_viewports()) {
    if (vp.is_tv) {
      continue; // Rows of cards instead of a grid: see the TV library tests.
    }
    UiState state = library_state(presets);
    state.visual_id = "0";
    state.skip_flashing = true;

    const InputMode mode = ui::default_input_mode(vp);
    const LayoutResult top = ui::compute_layout(state, vp, mode);
    INFO("viewport=" << vp.name);
    CHECK(ui::lint_layout(top).passed());
    REQUIRE(top.library_scroll.open);
    CHECK(top.library_scroll.filtered_count == 36U);
    CHECK(top.library_scroll.scroll_offset == 0.0F);
    CHECK(top.library_scroll.laid_out_cards < 36U);

    const auto find_widget = [](const LayoutResult& l, std::string_view id) -> const WidgetBox* {
      for (const WidgetBox& w : l.widgets) {
        if (w.id == id) {
          return &w;
        }
      }
      return nullptr;
    };
    CHECK(find_widget(top, "library_chip_all")->label == "All 36");
    CHECK(find_widget(top, "library_chip_liked")->label == "Liked 1");
    CHECK(find_widget(top, "library_chip_calm")->label == "Calm 1");
    CHECK(find_widget(top, "library_chip_wild")->label == "Wild 1");
    CHECK(find_widget(top, "library_heart_0") != nullptr);
    CHECK(find_widget(top, "library_flashes_1") != nullptr);
    CHECK(find_widget(top, "library_thumb_0")->border_width ==
          Catch::Approx(3.0F * vp.density_scale));
    CHECK(find_widget(top, "library_card_0") != nullptr);
    CHECK(find_widget(top, "library_card_35") == nullptr);

    // Scroll all the way past the bottom: clamps to max_scroll and reaches the 36th card.
    state.library_scroll_offset = top.library_scroll.max_scroll + 5000.0F;
    const LayoutResult bottom = ui::compute_layout(state, vp, mode);
    CHECK(ui::lint_layout(bottom).passed());
    CHECK(bottom.library_scroll.scroll_offset == Catch::Approx(top.library_scroll.max_scroll));
    const WidgetBox* last_name = find_widget(bottom, "library_name_35");
    REQUIRE(last_name != nullptr);
    CHECK(last_name->label == "Preset Card 35");
    CHECK(find_widget(bottom, "library_card_0") == nullptr);
  }

  // Verify draw_rect_cmd and draw_text_cmd strictly honor clip_rect.
  ui::RgbaImage img = ui::make_solid_image(100, 100, {0, 0, 0, 255});
  const ui::Rect clip{20.0F, 30.0F, 60.0F, 20.0F};
  ui::draw_rect_cmd(img, ui::DrawRectCmd{
                             .rect = {10.0F, 10.0F, 80.0F, 80.0F},
                             .clip_rect = clip,
                             .fill_rgba = {255, 0, 0, 255},
                             .border_rgba = {0, 0, 0, 0},
                             .border_width = 0.0F,
                             .corner_radius = 0.0F,
                         });
  ui::draw_text_cmd(img, ui::DrawTextCmd{
                             .text = "CLIPPED TEXT",
                             .x = 12.0F,
                             .y = 26.0F,
                             .max_width = 88.0F,
                             .clip_rect = clip,
                             .color_rgba = {0, 255, 0, 255},
                         });
  for (std::uint32_t y = 0; y < 100; ++y) {
    for (std::uint32_t x = 0; x < 100; ++x) {
      const bool inside = (x >= 20 && x < 80 && y >= 30 && y < 50);
      const std::size_t idx = (std::size_t{y} * 100 + x) * 4U;
      if (!inside) {
        REQUIRE(img.rgba[idx + 0] == 0U);
        REQUIRE(img.rgba[idx + 1] == 0U);
        REQUIRE(img.rgba[idx + 2] == 0U);
      }
    }
  }
}

TEST_CASE("Library virtualizes 10,000 entries to only visible rows plus one above and below",
          "[ui][layout][library]") {
  const std::vector<ui::VisualItem> huge = numbered_visuals(10000, "Visual ");
  UiState state = library_state(huge);
  const Viewport vp = ui::mobile_viewport();
  const LayoutResult first = ui::compute_layout(state, vp, InputMode::Touch);
  REQUIRE(first.library_scroll.open);
  CHECK(first.library_scroll.filtered_count == 10000U);

  const float stride = first.library_scroll.row_stride;
  const float grid_h = first.library_scroll.grid_rect.h;
  const std::size_t expected_visible_rows =
      static_cast<std::size_t>(std::floor(grid_h / stride)) + 1U;
  // Row 0 has no buffer row above, only 1 below.
  CHECK(first.library_scroll.laid_out_cards <= (expected_visible_rows + 2U) * 2U);

  // Scroll to row 2500 (middle of 5000 rows).
  state.library_scroll_offset = 2500.0F * stride;
  const LayoutResult mid = ui::compute_layout(state, vp, InputMode::Touch);
  const std::size_t first_visible =
      static_cast<std::size_t>(std::floor(mid.library_scroll.scroll_offset / stride));
  const std::size_t last_visible =
      static_cast<std::size_t>(std::floor((mid.library_scroll.scroll_offset + grid_h) / stride));
  const std::size_t expected_cards = ((last_visible + 2U) - (first_visible - 1U)) * 2U;
  const auto find_widget = [](const LayoutResult& l, std::string_view id) -> const WidgetBox* {
    for (const WidgetBox& w : l.widgets) {
      if (w.id == id) {
        return &w;
      }
    }
    return nullptr;
  };
  CHECK(mid.library_scroll.laid_out_cards == expected_cards);
  CHECK(find_widget(mid, "library_card_" + std::to_string((first_visible - 1U) * 2U)) != nullptr);
  CHECK(find_widget(mid, "library_card_" + std::to_string((first_visible - 2U) * 2U)) == nullptr);
  CHECK(find_widget(mid, "library_card_" + std::to_string((last_visible + 1U) * 2U)) != nullptr);
  CHECK(find_widget(mid, "library_card_" + std::to_string((last_visible + 2U) * 2U)) == nullptr);

  // Chip Down targets the first visible row, not the off-screen buffer row above.
  const std::array<DPadKey, 1> down_key{DPadKey::Down};
  CHECK(ui::apply_dpad_sequence(mid, "library_chip_all", down_key) ==
        "library_card_" + std::to_string(first_visible * 2U));
  CHECK(ui::lint_layout(mid).focus_reachability_ok);
}

TEST_CASE("Library uses cached counts and filtered indices for 10,000 entries",
          "[ui][layout][library]") {
  std::vector<ui::VisualItem> huge = numbered_visuals(10000, "Visual ");
  for (std::size_t i = 0; i < huge.size(); ++i) {
    huge[i].mood = (i % 4U == 0U)   ? core::Mood::Calm
                   : (i % 4U == 1U) ? core::Mood::Wild
                                    : core::Mood::Flow;
    huge[i].liked = (i % 2U == 0U);
  }
  UiState state = library_state(huge);
  state.library_filter = ui::LibraryFilter::Calm;
  state.library_cache = ui::build_library_cache(state.visuals, state.library_filter);
  REQUIRE(state.library_cache != nullptr);
  CHECK(state.library_cache->counts.all == 10000U);
  CHECK(state.library_cache->counts.liked == 5000U);
  CHECK(state.library_cache->counts.calm == 2500U);
  CHECK(state.library_cache->counts.flow == 5000U);
  CHECK(state.library_cache->counts.wild == 2500U);
  CHECK(state.library_cache->filtered_indices.size() == 2500U);

  const Viewport vp = ui::desktop_viewport();
  const LayoutResult first = ui::compute_layout(state, vp, InputMode::Pointer);
  REQUIRE(first.library_scroll.open);
  CHECK(first.library_scroll.filtered_count == 2500U);

  const float stride = first.library_scroll.row_stride;
  const float grid_h = first.library_scroll.grid_rect.h;
  state.library_scroll_offset = 600.0F * stride;
  const LayoutResult mid = ui::compute_layout(state, vp, InputMode::Pointer);
  CHECK(mid.library_scroll.scroll_offset == Catch::Approx(600.0F * stride));

  const std::size_t first_visible =
      static_cast<std::size_t>(std::floor(mid.library_scroll.scroll_offset / stride));
  const std::size_t last_visible =
      static_cast<std::size_t>(std::floor((mid.library_scroll.scroll_offset + grid_h) / stride));
  const std::size_t expected_cards = ((last_visible + 2U) - (first_visible - 1U)) * 2U;
  CHECK(mid.library_scroll.laid_out_cards == expected_cards);

  const std::string expected_first_name = "Visual " + std::to_string(first_visible * 2U * 4U);
  const auto find_widget = [](const LayoutResult& l, std::string_view id) -> const WidgetBox* {
    for (const WidgetBox& w : l.widgets) {
      if (w.id == id) {
        return &w;
      }
    }
    return nullptr;
  };
  const WidgetBox* card_name =
      find_widget(mid, "library_name_" + std::to_string(first_visible * 2U));
  REQUIRE(card_name != nullptr);
  CHECK(card_name->label == expected_first_name);
}

TEST_CASE("Library empty Liked text matches the UI spec on mobile and TV",
          "[ui][layout][library]") {
  const std::vector<ui::VisualItem> items = numbered_visuals(4, "Preset ");
  UiState state = library_state(items);
  state.library_filter = ui::LibraryFilter::Liked;

  const auto collect_empty_text = [](const LayoutResult& layout) {
    std::string combined;
    for (const WidgetBox& w : layout.widgets) {
      if (w.id.rfind("library_empty", 0) == 0) {
        if (!combined.empty()) {
          combined += ' ';
        }
        combined += w.label;
      }
    }
    return combined;
  };
  CHECK(collect_empty_text(ui::compute_layout(state, ui::mobile_viewport(), InputMode::Touch)) ==
        "Nothing liked yet. Double-tap a visual while it plays and it shows up here.");
  CHECK(collect_empty_text(ui::compute_layout(state, ui::desktop_viewport(), InputMode::Pointer)) ==
        "Nothing liked yet. Click the heart while a visual plays and it shows up here.");
  // A TV has no chip that leads here.
  CHECK(collect_empty_text(ui::compute_layout(state, ui::tv_viewport(), InputMode::DPad)) ==
        "No visuals available.");
}

TEST_CASE("a visual without a thumbnail leaves its picture plain: the name is below",
          "[ui][layout][library]") {
  std::vector<ui::VisualItem> items = numbered_visuals(4, "Preset ");
  items[0].thumbnail.clear();
  const UiState state = library_state(items);
  for (const Viewport& vp : ui::default_viewports()) {
    INFO("viewport=" << vp.name);
    const LayoutResult layout = ui::compute_layout(state, vp, ui::default_input_mode(vp));
    CHECK(std::count_if(layout.widgets.begin(), layout.widgets.end(), [&](const WidgetBox& w) {
            // The TV names the focused visual once more, over the large preview.
            return w.label == items[0].title && w.id != "tv_preview_name";
          }) == 1);
  }
}

TEST_CASE("Short viewport clips the library cleanly inside its panel", "[ui][layout]") {
  const std::vector<ui::VisualItem> presets = numbered_visuals(32, "Preset ");

  const UiState state = library_state(presets);

  for (const Viewport& vp :
       {Viewport{"short", 640, 220, 1.0F, false}, Viewport{"ultra_short", 640, 110, 1.0F, false}}) {
    INFO("viewport=" << vp.name);
    const LayoutResult layout = ui::compute_layout(state, vp, InputMode::Pointer);
    const ui::Rect& panel = layout.library_scroll.panel_rect;
    CHECK(layout.library_scroll.open);
    CHECK(panel.y >= 0.0F);
    CHECK(panel.y + panel.h <= static_cast<float>(vp.height));

    bool cards = false;
    for (const WidgetBox& w : layout.widgets) {
      cards = cards || w.id.rfind("library_card_", 0) == 0;
      const float top = w.clip_rect ? std::max(w.rect.y, w.clip_rect->y) : w.rect.y;
      const float bottom = w.clip_rect
                               ? std::min(w.rect.y + w.rect.h, w.clip_rect->y + w.clip_rect->h)
                               : w.rect.y + w.rect.h;
      CHECK(top >= panel.y - 0.01F);
      CHECK(bottom <= panel.y + panel.h + 0.01F);
    }
    CHECK(cards == (vp.name == "short" || vp.name == "ultra_short"));
  }
}

TEST_CASE("Library focus ring stays clipped to the panel for scrolled cards",
          "[ui][layout][dpad]") {
  const std::vector<ui::VisualItem> presets = numbered_visuals(20, "Preset ");

  const Viewport vp = ui::tv_viewport();
  UiState state = library_state(presets);
  state.focused_id = "library_card_0";

  const LayoutResult top_layout = ui::compute_layout(state, vp, InputMode::DPad);
  const auto find_focus_ring = [](const LayoutResult& l) -> std::optional<ui::DrawRectCmd> {
    for (const ui::DrawRectCmd& cmd : commands_of<ui::DrawRectCmd>(l.draw_list)) {
      if (cmd.is_focus_ring) {
        return cmd;
      }
    }
    return std::nullopt;
  };
  const std::optional<ui::DrawRectCmd> first_ring = find_focus_ring(top_layout);
  REQUIRE(first_ring.has_value());
  REQUIRE(first_ring->clip_rect.has_value());
  CHECK(first_ring->clip_rect->y <= first_ring->rect.y + 0.01F);
  CHECK(first_ring->clip_rect->y >= top_layout.library_scroll.panel_rect.y - 0.01F);
  CHECK(first_ring->clip_rect->y + first_ring->clip_rect->h <=
        top_layout.library_scroll.panel_rect.y + top_layout.library_scroll.panel_rect.h + 0.01F);

  // Scroll to bottom and focus the last visible card.
  state.library_scroll_offset = top_layout.library_scroll.max_scroll;
  state.focused_id = "library_card_19";
  const LayoutResult bot_layout = ui::compute_layout(state, vp, InputMode::DPad);
  const std::optional<ui::DrawRectCmd> last_ring = find_focus_ring(bot_layout);
  REQUIRE(last_ring.has_value());
  REQUIRE(last_ring->clip_rect.has_value());
  CHECK(last_ring->clip_rect->y + last_ring->clip_rect->h >=
        last_ring->rect.y + last_ring->rect.h - 0.01F);
  CHECK(last_ring->clip_rect->y + last_ring->clip_rect->h <=
        bot_layout.library_scroll.panel_rect.y + bot_layout.library_scroll.panel_rect.h + 0.01F);
}

TEST_CASE("Names too long for their box are cut with an ellipsis on every screen",
          "[ui][layout][lint]") {
  const std::string name = "\xC5\x81ukasz & Rovastar - Hyperkaleidoscope (Glow Mix) [Extended "
                           "Remix for Very Wide Screens, Second Edition]";
  REQUIRE(name.size() > 80U);
  for (const Viewport& vp : ui::default_viewports()) {
    UiState controls{.screen = UiScreen::Controls};
    controls.title = name;
    controls.author = name;
    std::size_t cut = 0;
    for (const UiState& state : {controls, library_state({{.id = "a", .title = name}})}) {
      const LayoutResult layout = ui::compute_layout(state, vp, ui::default_input_mode(vp));
      INFO("viewport=" << vp.name);
      CHECK(ui::lint_layout(layout).text_overflow_ok);
      for (const WidgetBox& w : layout.widgets) {
        CHECK(w.text_width_px <= w.available_text_width_px);
        cut += w.label.ends_with("\xE2\x80\xA6") ? 1U : 0U;
      }
    }
    CHECK(cut >= 2U); // Name and author in the controls; a TV's library row holds the name.
  }
}

TEST_CASE("Scaled rasterizer drops glyphs wholly off the top-left edge and bad scales",
          "[ui][raster]") {
  const auto alpha_sum = [](const ui::RgbaImage& img) {
    unsigned total = 0;
    for (std::size_t i = 3; i < img.rgba.size(); i += 4U) {
      total += img.rgba[i];
    }
    return total;
  };
  ui::DrawList list;
  list.width = 32;
  list.height = 32;
  ui::DrawTextCmd letter{
      .text = "W", .x = -40.0F, .y = -40.0F, .color_rgba = ColorRgba{255, 255, 255, 255}};
  list.commands = {letter};

  // At half scale the glyph sits near (-20, -20): nothing may land on row or column 0.
  ui::RgbaImage target = ui::make_solid_image(16, 16, {0, 0, 0, 0});
  ui::rasterize_draw_list(target, list, 0.5F, 0.5F);
  CHECK(alpha_sum(target) == 0U);

  // The same glyph on screen does draw, so the check above is not vacuous.
  letter.x = 4.0F;
  letter.y = 4.0F;
  list.commands = {letter};
  ui::rasterize_draw_list(target, list, 0.5F, 0.5F);
  CHECK(alpha_sum(target) > 0U);

  list.commands.push_back(ui::DrawRectCmd{.rect = {0.0F, 0.0F, 32.0F, 32.0F},
                                          .fill_rgba = ColorRgba{255, 255, 255, 255}});
  for (const float bad : {std::numeric_limits<float>::infinity(),
                          std::numeric_limits<float>::quiet_NaN(), 0.0F, -0.5F}) {
    ui::RgbaImage untouched = ui::make_solid_image(16, 16, {0, 0, 0, 0});
    ui::rasterize_draw_list(untouched, list, bad, 0.5F);
    ui::rasterize_draw_list(untouched, list, 0.5F, bad);
    CHECK(alpha_sum(untouched) == 0U);
  }
}

TEST_CASE("Scaled rasterizer scales clip rects with the draw list", "[ui][raster]") {
  const auto alpha_at = [](const ui::RgbaImage& img, std::uint32_t x, std::uint32_t y) {
    return img.rgba[(std::size_t{y} * img.width + x) * 4U + 3U];
  };
  const auto any_alpha_from_column = [](const ui::RgbaImage& img, std::uint32_t first) {
    for (std::uint32_t y = 0; y < img.height; ++y) {
      for (std::uint32_t x = first; x < img.width; ++x) {
        if (img.rgba[(std::size_t{y} * img.width + x) * 4U + 3U] != 0U) {
          return true;
        }
      }
    }
    return false;
  };
  const ui::Rect left_half{0.0F, 0.0F, 32.0F, 64.0F}; // Viewport pixels of a 64x64 list.
  ui::DrawList list;
  list.width = 64;
  list.height = 64;
  list.commands.push_back(ui::DrawTextCmd{.text = "WWWWWWWW",
                                          .x = 0.0F,
                                          .y = 0.0F,
                                          .clip_rect = left_half,
                                          .color_rgba = ColorRgba{255, 255, 255, 255}});

  // Unclipped, this text runs past the middle; clipped, it stops at target column 16.
  ui::RgbaImage text = ui::make_solid_image(32, 32, {0, 0, 0, 0});
  ui::rasterize_draw_list(text, list, 0.5F, 0.5F);
  CHECK(any_alpha_from_column(text, 0));
  CHECK_FALSE(any_alpha_from_column(text, 16));

  list.commands.clear();
  list.commands.push_back(ui::DrawRectCmd{.rect = {0.0F, 0.0F, 64.0F, 64.0F},
                                          .clip_rect = left_half,
                                          .fill_rgba = ColorRgba{255, 255, 255, 255}});
  ui::RgbaImage rect = ui::make_solid_image(32, 32, {0, 0, 0, 0});
  ui::rasterize_draw_list(rect, list, 0.5F, 0.5F);
  CHECK(alpha_at(rect, 15, 31) == 255U);
  CHECK_FALSE(any_alpha_from_column(rect, 16));
}

TEST_CASE("Contrast is measured over a white visual through every panel below", "[ui][lint]") {
  const ui::UiTheme theme;
  const ui::Rect panel{100.0F, 100.0F, 400.0F, 200.0F};
  const ui::Rect inside{120.0F, 120.0F, 200.0F, 60.0F};
  const auto passes = [](std::vector<WidgetBox> widgets) {
    LayoutResult layout;
    layout.viewport = ui::desktop_viewport();
    layout.widgets = std::move(widgets);
    return ui::lint_layout(layout).contrast_ratio_ok;
  };
  const auto box = [](ui::Rect rect, ColorRgba bg, std::string label = "",
                      ColorRgba fg = {255, 255, 255, 255}) {
    WidgetBox w;
    w.id = "box";
    w.label = std::move(label);
    w.rect = rect;
    w.fg_rgba = fg;
    w.bg_rgba = bg;
    w.available_text_width_px = 100.0F;
    return w;
  };

  // A translucent fill that would pass over black is too light over white.
  CHECK_FALSE(passes({box(inside, {12, 10, 15, 100}, "Text")}));
  CHECK_FALSE(passes({box(inside, theme.raised, "Text")}));
  CHECK_FALSE(passes({box(inside, {0, 0, 0, 0}, "Text")}));
  CHECK(passes({box(inside, theme.pane, "Text")}));

  // A button counts the panel it is on, but not one beside, above, or hidden.
  CHECK(passes({box(panel, theme.pane), box(inside, theme.raised, "Text")}));
  CHECK_FALSE(passes({box(inside, theme.raised, "Text"), box(panel, theme.pane)}));
  CHECK_FALSE(passes(
      {box({600.0F, 100.0F, 400.0F, 200.0F}, theme.pane), box(inside, theme.raised, "Text")}));
  WidgetBox hidden = box(panel, theme.pane);
  hidden.visible = false;
  CHECK_FALSE(passes({hidden, box(inside, theme.raised, "Text")}));

  // Only the part of a row that shows has to be on the panel.
  WidgetBox row = box({120.0F, 60.0F, 200.0F, 80.0F}, theme.raised, "Text");
  CHECK_FALSE(passes({box(panel, theme.pane), row}));
  row.clip_rect = panel;
  CHECK(passes({box(panel, theme.pane), row}));
}

TEST_CASE("Every text color of the theme is readable on the fills it belongs to", "[ui][theme]") {
  const ui::UiTheme theme;
  struct Pair {
    const char* name;
    ColorRgba text;
    std::vector<ColorRgba> fills; // From the visual up.
  };
  const Pair pairs[] = {
      {"ink on pane", theme.ink, {theme.pane}},
      {"ink on raised", theme.ink, {theme.pane, theme.raised}},
      {"ink on solid", theme.ink, {theme.solid}},
      {"ink_secondary on pane", theme.ink_secondary, {theme.pane}},
      {"ink_secondary on raised", theme.ink_secondary, {theme.pane, theme.raised}},
      {"ink_on_light on ink", theme.ink_on_light, {theme.ink}},
      {"ink_on_light_secondary on ink", theme.ink_on_light_secondary, {theme.ink}},
      {"ink_on_accent on accent", theme.ink_on_accent, {theme.accent}},
      {"accent_text on pane", theme.accent_text, {theme.pane}},
  };
  for (const Pair& pair : pairs) {
    INFO(pair.name);
    LayoutResult layout;
    for (const ColorRgba fill : pair.fills) {
      WidgetBox w;
      w.rect = {0.0F, 0.0F, 100.0F, 40.0F};
      w.bg_rgba = fill;
      layout.widgets.push_back(w);
    }
    layout.widgets.back().label = "Text";
    layout.widgets.back().fg_rgba = pair.text;
    CHECK(ui::lint_layout(layout).contrast_ratio_ok);
  }
}

TEST_CASE("text_density follows the system font size within limits and not on TV", "[ui][text]") {
  Viewport vp = ui::mobile_viewport();
  CHECK(ui::text_density(vp) == 3.0F);
  vp.text_scale = 1.2F;
  CHECK(ui::text_density(vp) == Catch::Approx(3.6F));
  vp.text_scale = 2.0F;
  CHECK(ui::text_density(vp) == Catch::Approx(3.9F));
  for (const float small : {0.85F, 0.0F, -1.0F, std::numeric_limits<float>::quiet_NaN()}) {
    vp.text_scale = small;
    CHECK(ui::text_density(vp) == 3.0F);
  }
  Viewport tv = ui::tv_viewport();
  tv.text_scale = 1.3F;
  CHECK(ui::text_density(tv) == 1.5F);
}

TEST_CASE("Larger system text grows the text rows but not the buttons", "[ui][layout][lint]") {
  const auto find = [](const LayoutResult& layout, std::string_view id) {
    return *std::find_if(layout.widgets.begin(), layout.widgets.end(),
                         [id](const WidgetBox& w) { return w.id == id; });
  };
  for (const SceneSpec& scene : ui::default_scenes()) {
    for (Viewport vp : ui::default_viewports()) {
      for (const float scale : {1.15F, 1.3F}) {
        INFO("scene=" << scene.id << " viewport=" << vp.name << " scale=" << scale);
        vp.text_scale = 1.0F;
        const LayoutResult normal = ui::evaluate_scene(scene, vp).layout;
        vp.text_scale = scale;
        const SceneEvaluation large = ui::evaluate_scene(scene, vp);
        CHECK(large.lint.passed());
        if (scene.id != "controls") {
          continue;
        }
        // Text grows, buttons do not, and TV ignores the setting.
        const WidgetBox before = find(normal, "preset_title");
        const WidgetBox after = find(large.layout, "preset_title");
        CHECK(after.text_density == Catch::Approx(before.text_density * (vp.is_tv ? 1.0F : scale)));
        CHECK(after.rect.h >= before.rect.h);
        CHECK(find(large.layout, "next").rect.h == find(normal, "next").rect.h);
        CHECK(find(large.layout, "next").icon_px == find(normal, "next").icon_px);
        CHECK(find(large.layout, "transport_dock").rect.h >= find(normal, "transport_dock").rect.h);
      }
    }
  }

  // The drawn text has the size the layout measured.
  Viewport vp = ui::mobile_viewport();
  vp.text_scale = 1.3F;
  const LayoutResult layout = make_valid_layout(vp, InputMode::Touch);
  const std::vector<ui::DrawTextCmd> texts = commands_of<ui::DrawTextCmd>(layout.draw_list);
  for (const ui::DrawTextCmd& cmd : texts) {
    INFO(cmd.text);
    CHECK(ui::measure_text(cmd.style, cmd.text, cmd.density) <= cmd.max_width);
  }
  CHECK(std::any_of(texts.begin(), texts.end(),
                    [](const ui::DrawTextCmd& cmd) { return cmd.density == Catch::Approx(3.9F); }));
}

std::optional<WidgetBox> widget(const LayoutResult& layout, std::string_view id) {
  for (const WidgetBox& w : layout.widgets) {
    if (w.id == id) {
      return w;
    }
  }
  return std::nullopt;
}

LayoutResult controls_on(const Viewport& vp, UiState state = ui::default_scenes().front().state) {
  return ui::compute_layout(state, vp, ui::default_input_mode(vp));
}

TEST_CASE("the form factor follows the size in dp inside the insets", "[ui][layout]") {
  using ui::FormFactor;
  const auto touch = [](std::uint32_t w, std::uint32_t h, ui::Insets insets = {}) {
    Viewport vp{.name = "v", .width = w, .height = h, .density_scale = 1.0F, .insets = insets};
    return ui::form_factor(vp, InputMode::Touch);
  };
  CHECK(touch(390, 844) == FormFactor::Dock);
  CHECK(touch(599, 900) == FormFactor::Dock);
  CHECK(touch(600, 900) == FormFactor::WideDock);
  CHECK(touch(844, 390) == FormFactor::Bar);
  CHECK(touch(680, 390) == FormFactor::Bar);
  CHECK(touch(679, 390) == FormFactor::WideDock);
  CHECK(touch(700, 390, {.left = 30.0F}) == FormFactor::WideDock); // 670 dp are left.
  CHECK(touch(844, 600) == FormFactor::WideDock);                  // Not low enough.
  CHECK(ui::form_factor(ui::desktop_viewport(), InputMode::Pointer) == FormFactor::Bar);
  CHECK(ui::form_factor({"d", 839, 900, 1.0F, false}, InputMode::Pointer) == FormFactor::WideDock);
  CHECK(ui::form_factor(ui::foldable_viewport(), InputMode::Touch) == FormFactor::WideDock);
  CHECK(ui::form_factor(ui::tv_viewport(), InputMode::DPad) == FormFactor::Tv);
}

TEST_CASE("the dock has the sizes of the spec on a phone, a narrow phone, and a foldable",
          "[ui][layout]") {
  const auto width_dp = [](const LayoutResult& layout, std::string_view id) {
    return widget(layout, id)->rect.w / layout.viewport.density_scale;
  };
  const std::array<std::string_view, 5> row{"presets_drawer", "prev", "play_pause_lock", "next",
                                            "more"};
  struct Case {
    Viewport viewport;
    float panel;
    std::array<float, 5> sizes;
    float gap;
    float bottom;
  };
  const Viewport phone{"phone", 390, 844, 1.0F, false};
  const Viewport at_360{"phone", 360, 780, 1.0F, false};
  const Viewport at_320{"phone", 320, 700, 1.0F, false};
  const Viewport fold{"foldable", 750, 832, 1.0F, false};
  for (const Case& c : {Case{phone, 358.0F, {52, 56, 76, 56, 52}, 8.5F, 20.0F},
                        Case{at_360, 344.0F, {48, 48, 64, 48, 48}, 18.0F, 20.0F},
                        Case{at_320, 304.0F, {48, 48, 64, 48, 48}, 8.0F, 20.0F},
                        Case{fold, 452.0F, {52, 56, 76, 56, 52}, 32.0F, 28.0F}}) {
    INFO("width=" << c.viewport.width);
    const LayoutResult layout = controls_on(c.viewport);
    const ui::Rect panel = widget(layout, "transport_dock")->rect;
    CHECK(panel.w == Catch::Approx(c.panel));
    CHECK(panel.x == Catch::Approx((static_cast<float>(c.viewport.width) - c.panel) / 2.0F));
    CHECK(static_cast<float>(c.viewport.height) - panel.y - panel.h == Catch::Approx(c.bottom));
    for (std::size_t i = 0; i < row.size(); ++i) {
      CHECK(width_dp(layout, row[i]) == Catch::Approx(c.sizes[i]));
    }
    for (std::size_t i = 1; i < row.size(); ++i) {
      const ui::Rect left = widget(layout, row[i - 1])->rect;
      CHECK(widget(layout, row[i])->rect.x - left.x - left.w == Catch::Approx(c.gap));
    }
    CHECK(widget(layout, "mood")->rect.h == Catch::Approx(48.0F));
    CHECK(widget(layout, "mood_detail")->label == "13 s");
    CHECK_FALSE(widget(layout, "fullscreen").has_value());
  }
}

TEST_CASE("the bar is one row, with Full screen only on desktop", "[ui][layout]") {
  UiState no_music = ui::default_scenes().front().state;
  no_music.music_controls = false;
  const LayoutResult desktop = controls_on(ui::desktop_viewport(), no_music);
  const LayoutResult landscape = controls_on(ui::landscape_phone_viewport());
  for (const LayoutResult* layout : {&desktop, &landscape}) {
    float x = 0.0F;
    for (const std::string_view id :
         {"favorite", "presets_drawer", "prev", "play_pause_lock", "next", "more", "mood"}) {
      INFO(layout->viewport.name << " " << id);
      const ui::Rect rect = widget(*layout, id)->rect;
      CHECK(rect.x >= x);
      x = rect.x + rect.w;
    }
  }
  CHECK(widget(desktop, "fullscreen").has_value());
  CHECK_FALSE(widget(landscape, "fullscreen").has_value());
  CHECK(widget(desktop, "transport_dock")->rect.x == Catch::Approx(28.0F));
  CHECK(widget(landscape, "transport_dock")->rect.x == Catch::Approx(14.0F * 2.75F));
  // Stay is centered; from 1000 dp the mood button is one line, below it two.
  const ui::Rect stay = widget(desktop, "play_pause_lock")->rect;
  CHECK(stay.x + stay.w / 2.0F == Catch::Approx(640.0F));
  CHECK(widget(desktop, "mood_name")->rect.y == widget(desktop, "mood_detail")->rect.y);
  CHECK(widget(landscape, "mood_name")->rect.y < widget(landscape, "mood_detail")->rect.y);

  // A narrow bar keeps the right group whole and cuts the name.
  UiState state = ui::default_scenes().front().state;
  state.title = std::string(90, 'W');
  state.locked = true;
  const LayoutResult narrow = controls_on({"phone_w", 680, 360, 1.0F, false}, state);
  CHECK(widget(narrow, "preset_title")->label.ends_with("\xE2\x80\xA6"));
  CHECK(widget(narrow, "mood_detail")->label == "Staying");
  const ui::Rect mood = widget(narrow, "mood")->rect;
  CHECK(widget(narrow, "next")->rect.x + widget(narrow, "next")->rect.w < mood.x);
}

TEST_CASE("every layout shows, focuses, and reads the buttons in one order", "[ui][layout][dpad]") {
  std::vector<std::string> order{
      "hide", "favorite", "presets_drawer", "prev", "play_pause_lock", "next", "more", "mood"};
  const std::vector<std::string> tv_order = order;
  order.insert(order.end(), {"music_prev", "music_play_pause", "music_next"});
  const std::array<std::string_view, 5> transport{"presets_drawer", "prev", "play_pause_lock",
                                                  "next", "more"};
  std::vector<Viewport> viewports = ui::default_viewports();
  viewports.push_back({"narrow_bar", 680, 360, 1.0F, false});
  for (const Viewport& vp : viewports) {
    INFO("viewport=" << vp.name);
    const LayoutResult layout = controls_on(vp);
    // Widgets are in reading order for the screen reader, focus links in Tab order.
    std::vector<std::string> read;
    for (const WidgetBox& w : layout.widgets) {
      if (w.focusable && w.id != "fullscreen") {
        read.push_back(w.id);
      }
    }
    CHECK(read == (vp.is_tv ? tv_order : order));
    std::vector<std::string> focus;
    for (const ui::FocusLink& link : layout.focus_links) {
      if (link.from != "fullscreen") {
        focus.push_back(link.from);
      }
    }
    CHECK(focus == (vp.is_tv ? tv_order : order));
    for (std::size_t i = 1; i < transport.size(); ++i) {
      const ui::Rect left = widget(layout, transport[i - 1])->rect;
      CHECK(widget(layout, transport[i])->rect.x >= left.x + left.w);
    }
    // Stay sits midway between Previous and Next.
    const auto center = [&](std::string_view id) {
      const ui::Rect rect = widget(layout, id)->rect;
      return rect.x + rect.w * 0.5F;
    };
    if (!vp.is_tv) { // The TV buttons are as wide as their words.
      CHECK(center("play_pause_lock") ==
            Catch::Approx((center("prev") + center("next")) * 0.5F).margin(0.5));
    }
  }
}

TEST_CASE("the music controls fit every screen and never touch another control",
          "[ui][layout][lint][music]") {
  const std::array<std::string_view, 3> music{"music_prev", "music_play_pause", "music_next"};
  UiState state = ui::default_scenes().front().state;
  state.liked = true;
  UiState no_music = state;
  no_music.music_controls = false;
  std::vector<std::pair<Viewport, InputMode>> screens;
  for (const std::uint32_t w : {320U, 360U, 390U, 480U, 599U, 600U, 640U, 680U, 740U, 800U, 840U,
                                851U, 915U, 999U, 1000U, 1280U, 1439U, 1440U, 1920U}) {
    for (const std::uint32_t h : {320U, 360U, 400U, 479U, 480U, 720U, 1080U}) {
      for (const float text : {1.0F, 1.3F}) {
        const Viewport vp{
            .name = "v", .width = w, .height = h, .density_scale = 1.0F, .text_scale = text};
        screens.emplace_back(vp, InputMode::Touch);
        screens.emplace_back(vp, InputMode::Pointer);
      }
    }
  }
  for (const auto& [vp, mode] : screens) {
    INFO(vp.width << "x" << vp.height << " text " << vp.text_scale << " mode "
                  << static_cast<int>(mode));
    const LayoutResult layout = ui::compute_layout(state, vp, mode);
    CHECK(ui::lint_layout(layout).passed());
    const ui::Rect panel = widget(layout, "transport_dock")->rect;
    CHECK(panel.y >= 0.0F);
    // The name keeps some room, unless the window had none for it before.
    const float name_w = widget(layout, "preset_title")->rect.w;
    const float name_w_without =
        widget(ui::compute_layout(no_music, vp, mode), "preset_title")->rect.w;
    CHECK(name_w >= std::min(name_w_without, 110.0F));
    CHECK(widget(layout, "mood_name")->label == "Everything");
    for (const std::string_view id : music) {
      const ui::Rect rect = widget(layout, id)->rect;
      CHECK(rect.x >= panel.x);
      CHECK(rect.y >= panel.y);
      CHECK(rect.x + rect.w <= panel.x + panel.w);
      CHECK(rect.y + rect.h <= panel.y + panel.h);
      for (const WidgetBox& other : layout.widgets) {
        if (other.id == id || other.id == "transport_dock") {
          continue;
        }
        INFO(id << " and " << other.id);
        CHECK((other.rect.x + other.rect.w <= rect.x + 0.01F ||
               rect.x + rect.w <= other.rect.x + 0.01F ||
               other.rect.y + other.rect.h <= rect.y + 0.01F ||
               rect.y + rect.h <= other.rect.y + 0.01F));
      }
    }
  }
}

TEST_CASE("music has a labelled row, and shares one where height is short", "[ui][layout][music]") {
  const auto below_mood = [](const LayoutResult& layout) {
    const ui::Rect mood = widget(layout, "mood")->rect;
    return widget(layout, "music_next")->rect.y >= mood.y + mood.h;
  };
  for (const Viewport& vp : {ui::mobile_viewport(), ui::narrow_phone_viewport(),
                             ui::large_text_phone_viewport(), ui::foldable_viewport()}) {
    INFO(vp.name);
    const LayoutResult layout = controls_on(vp);
    CHECK(below_mood(layout));
    CHECK(widget(layout, "music_label")->label == "Music");
  }
  // Half of a split screen, and a wide phone in landscape. A narrower one keeps room for the name.
  CHECK_FALSE(below_mood(controls_on({"phone_split", 390, 420, 1.0F, false})));
  CHECK(below_mood(controls_on(ui::landscape_phone_viewport())));
  const Viewport wide{.name = "phone_landscape_wide", .width = 915, .height = 412};
  const LayoutResult landscape = controls_on(wide);
  CHECK_FALSE(below_mood(landscape));
  UiState state = ui::default_scenes().front().state;
  state.music_controls = false;
  CHECK(widget(landscape, "transport_dock")->rect.h ==
        widget(controls_on(wide, state), "transport_dock")->rect.h);
  // The desktop keeps Stay in the center beside it.
  const LayoutResult desktop = controls_on(ui::desktop_viewport());
  const ui::Rect stay = widget(desktop, "play_pause_lock")->rect;
  CHECK(stay.x + stay.w / 2.0F == Catch::Approx(640.0F));
  CHECK(widget(desktop, "music_label").has_value());
}

TEST_CASE("a bar with a row for the music puts the whole name in it", "[ui][layout][music]") {
  UiState state = ui::default_scenes().front().state;
  state.title = "Planet escher";
  state.author = "amandio c, flexi, martin";
  for (const std::uint32_t width : {680U, 740U, 800U, 844U, 860U}) {
    for (const float text : {1.0F, 1.3F}) {
      for (const ui::Language language : {ui::Language::English, ui::Language::Italian}) {
        for (const float notch : {0.0F, 40.0F}) {
          INFO(width << " text " << text << " language " << static_cast<int>(language) << " notch "
                     << notch);
          state.language = language;
          Viewport vp{.name = "v", .width = width, .height = 390, .text_scale = text};
          // A notch on each side, on a screen that much wider.
          vp.width += static_cast<std::uint32_t>(2.0F * notch);
          vp.insets = {.left = notch, .top = 0.0F, .right = notch, .bottom = 0.0F};
          const LayoutResult layout = controls_on(vp, state);
          CHECK(ui::lint_layout(layout).passed());
          const ui::Rect panel = widget(layout, "transport_dock")->rect;
          const ui::Rect stay = widget(layout, "play_pause_lock")->rect;
          const WidgetBox title = *widget(layout, "preset_title");
          const WidgetBox author = *widget(layout, "preset_author");
          CHECK(title.label == state.title);
          CHECK(author.label == state.author);
          CHECK(title.rect.y >= stay.y + stay.h);
          CHECK(author.rect.y + author.rect.h <= panel.y + panel.h);
          CHECK(author.rect.x + author.rect.w <= widget(layout, "music_label")->rect.x);
          CHECK(panel.h == Catch::Approx(140.0F)); // Large text does not make it taller.
        }
      }
    }
  }
}

TEST_CASE("the play button says only what the host knows", "[ui][layout][music]") {
  UiState state = ui::default_scenes().front().state;
  const auto button = [&state] {
    return *widget(controls_on(ui::mobile_viewport(), state), "music_play_pause");
  };
  state.music_playing = true;
  CHECK(button().accessible_label == "Pause music");
  CHECK(button().icon == ui::IconId::Pause);
  state.music_playing = false;
  CHECK(button().accessible_label == "Play music");
  CHECK(button().icon == ui::IconId::Play);
  state.music_playing.reset();
  CHECK(button().accessible_label == "Play or pause music");
  CHECK(button().icon == ui::IconId::PlayPause);

  // Without support, and on TV, nothing of it is there.
  const auto has_music = [](const LayoutResult& layout) {
    return std::any_of(layout.widgets.begin(), layout.widgets.end(),
                       [](const WidgetBox& w) { return w.id.starts_with("music"); });
  };
  CHECK_FALSE(has_music(controls_on(ui::tv_viewport(), state)));
  state.music_controls = false;
  for (const Viewport& vp : ui::default_viewports()) {
    CHECK_FALSE(has_music(controls_on(vp, state)));
  }
}

TEST_CASE("tall side panels sit at the bottom of a medium desktop window", "[ui][layout]") {
  const Viewport window{"desktop", 750, 832, 1.0F, false};
  for (const UiScreen screen : {UiScreen::Library, UiScreen::Settings}) {
    const LayoutResult layout =
        ui::compute_layout(UiState{.screen = screen}, window, InputMode::Pointer);
    const ui::Rect panel =
        widget(layout, screen == UiScreen::Library ? "library_panel" : "settings_panel")->rect;
    CHECK(panel.y + panel.h == Catch::Approx(832.0F - 16.0F));
    CHECK(panel.h == Catch::Approx(600.0F));
    // A low window shrinks the panel instead of pushing it off the top.
    const LayoutResult low = ui::compute_layout(
        UiState{.screen = screen}, {"desktop", 600, 620, 1.0F, false}, InputMode::Pointer);
    const ui::Rect rect =
        widget(low, screen == UiScreen::Library ? "library_panel" : "settings_panel")->rect;
    CHECK(rect.y == Catch::Approx(16.0F));
    CHECK(rect.h == Catch::Approx(588.0F));
  }
}

TEST_CASE("short viewports spend their height on content", "[ui][layout][lint]") {
  const UiState library = library_state(numbered_visuals(32, "Preset "));
  const UiState settings{.screen = UiScreen::Settings};
  for (const float text_scale : {1.0F, 1.3F}) {
    Viewport vp = ui::landscape_phone_viewport();
    vp.text_scale = text_scale;
    INFO("text_scale=" << text_scale);
    const LayoutResult lib = controls_on(vp, library);
    CHECK(ui::lint_layout(lib).passed());
    // The chips share the header row, clear of the title and Close.
    const ui::Rect chips = lib.library_scroll.chips_rect;
    const WidgetBox title = *widget(lib, "library_header");
    const ui::Rect close = widget(lib, "close")->rect;
    CHECK(title.text_style == ui::TextStyle::SheetTitle);
    CHECK(chips.x >= title.rect.x + title.rect.w);
    CHECK(title.label == "Library");
    // Left and Right walk the row as it looks: chips, then Close.
    const std::array<DPadKey, 1> left{DPadKey::Left};
    const std::array<DPadKey, 1> right{DPadKey::Right};
    const std::array<DPadKey, 1> down{DPadKey::Down};
    CHECK(ui::apply_dpad_sequence(lib, "close", left) == "library_chip_hidden");
    CHECK(ui::apply_dpad_sequence(lib, "library_chip_hidden", right) == "close");
    CHECK(ui::apply_dpad_sequence(lib, "close", down) == "library_card_0");
    CHECK(find_widget_ptr(lib, "library_chip_hidden") < find_widget_ptr(lib, "close"));
    CHECK(chips.x + chips.w <= close.x);
    CHECK(chips.y < close.y + close.h);
    CHECK(lib.library_scroll.grid_rect.y >= chips.y + chips.h);
    if (text_scale == 1.0F) { // One row and most of the next one's pictures.
      const ui::LibraryScrollInfo& s = lib.library_scroll;
      CHECK(s.grid_rect.h >= s.row_stride + s.row_height * 0.5F);
    }

    const LayoutResult set = controls_on(vp, settings);
    CHECK(ui::lint_layout(set).passed());
    CHECK_FALSE(widget(set, "settings_section_sound").has_value());
    CHECK_FALSE(widget(set, "settings_section_playback").has_value());
    CHECK(widget(set, "settings_mood").has_value());
  }
  // At 480 dp and above the headers stay.
  const LayoutResult tall = controls_on({"tall", 900, 480, 1.0F, false}, settings);
  CHECK(widget(tall, "settings_section_playback").has_value());
  CHECK(widget(tall, "sheet_header")->text_style == ui::TextStyle::Title);

  // Too narrow for the chips beside the title: they keep their own row.
  const LayoutResult narrow = controls_on({"narrow", 600, 400, 1.0F, false}, library);
  CHECK(narrow.library_scroll.chips_rect.y >=
        widget(narrow, "close")->rect.y + widget(narrow, "close")->rect.h);
}

TEST_CASE("with a mouse every library chip is in view", "[ui][layout][library]") {
  UiState state = library_state(numbered_visuals(500, "V"));
  state.library_chip_scroll_offset = 1000.0F; // Left from a touch strip: nothing scrolls here.
  const std::array viewports{ui::desktop_viewport(), Viewport{"window", 700, 420, 1.0F, false},
                             Viewport{"narrow", 420, 800, 1.0F, false}};
  for (const Viewport& vp : viewports) {
    for (const ui::Language language : {ui::Language::English, ui::Language::Italian}) {
      INFO(vp.name << (language == ui::Language::Italian ? " Italian" : " English"));
      state.language = language;
      const LayoutResult layout = ui::compute_layout(state, vp, InputMode::Pointer);
      CHECK(ui::lint_layout(layout).passed());
      const ui::LibraryScrollInfo& scroll = layout.library_scroll;
      CHECK(scroll.chips_max_scroll == 0.0F);
      CHECK(scroll.grid_rect.y >= scroll.chips_rect.y + scroll.chips_rect.h);
      std::vector<ui::Rect> chips;
      for (const char* id : {"library_chip_all", "library_chip_liked", "library_chip_calm",
                             "library_chip_flow", "library_chip_wild", "library_chip_hidden"}) {
        INFO(id);
        const ui::Rect chip = widget(layout, id)->rect;
        CHECK(chip.x >= scroll.chips_rect.x);
        CHECK(chip.x + chip.w <= scroll.chips_rect.x + scroll.chips_rect.w);
        CHECK(chip.y >= scroll.chips_rect.y);
        CHECK(chip.y + chip.h <= scroll.chips_rect.y + scroll.chips_rect.h + 0.01F);
        for (const ui::Rect& other : chips) {
          CHECK((chip.y >= other.y + other.h || chip.x >= other.x + other.w));
        }
        chips.push_back(chip);
      }
      REQUIRE(chips.back().y > chips.front().y);

      // Up and Down go through the rows of chips, between Close and the cards.
      const std::array<DPadKey, 1> up{DPadKey::Up};
      const std::array<DPadKey, 1> down{DPadKey::Down};
      std::string id = "library_chip_all";
      CHECK(ui::apply_dpad_sequence(layout, id, up) == "close");
      float y = chips.front().y;
      while (y < chips.back().y) {
        id = ui::apply_dpad_sequence(layout, id, down);
        REQUIRE(id.starts_with("library_chip_"));
        REQUIRE(widget(layout, id)->rect.y > y);
        y = widget(layout, id)->rect.y;
      }
      const std::string card = ui::apply_dpad_sequence(layout, id, down);
      CHECK(card == "library_card_0");
      const std::string back = ui::apply_dpad_sequence(layout, card, up);
      REQUIRE(back.starts_with("library_chip_"));
      CHECK(widget(layout, back)->rect.y == y);
    }
  }
}

TEST_CASE("Stay shows the elapsed time, or an outlined button while on", "[ui][layout]") {
  UiState state = ui::default_scenes().front().state;
  const Viewport phone = ui::mobile_viewport();
  const LayoutResult playing = controls_on(phone, state);
  CHECK(widget(playing, "play_pause_lock")->icon == ui::IconId::Pin);
  CHECK(commands_of<ui::DrawArcCmd>(playing.draw_list).size() == 1U);
  CHECK(widget(playing, "mood_name")->label == "Everything");

  state.locked = true;
  state.seconds_left.reset();
  state.pool = core::PlaybackPool::Calm;
  const LayoutResult held = controls_on(phone, state);
  const WidgetBox stay = *widget(held, "play_pause_lock");
  CHECK(stay.icon == ui::IconId::PinFilled);
  CHECK(stay.border_rgba.g == ui::default_dark_theme().accent.g);
  CHECK(stay.border_width > 0.0F);
  CHECK(stay.bg_rgba.a == ui::default_dark_theme().raised.a);
  CHECK(commands_of<ui::DrawArcCmd>(held.draw_list).empty());
  CHECK(widget(held, "mood_name")->label == "Calm");
  CHECK(widget(held, "mood_detail")->label == "Staying");
  CHECK(widget(held, "mood")->accessible_label == "What plays next: Calm, staying");

  state.locked = false;
  state.seconds_left = ui::countdown_seconds(100.0);
  CHECK(widget(controls_on(phone, state), "mood_detail")->label == "2 min");
}

TEST_CASE("the mood button keeps its two parts apart", "[ui][layout][mood]") {
  const UiState state = ui::default_scenes().front().state;
  for (const Viewport& vp : ui::default_viewports()) {
    INFO("viewport=" << vp.name);
    const LayoutResult layout = controls_on(vp, state);
    const ui::Rect mood = widget(layout, "mood_name")->rect;
    const ui::Rect detail = widget(layout, "mood_detail")->rect;
    // On one line a dot stands between them; stacked, they need none.
    const bool one_line = mood.y == detail.y;
    CHECK(widget(layout, "mood_separator").has_value() == one_line);
    if (one_line) {
      const ui::Rect dot = widget(layout, "mood_separator")->rect;
      CHECK(mood.x + mood.w <= dot.x);
      CHECK(dot.x + dot.w <= detail.x);
      CHECK(widget(layout, "mood_separator")->label.empty());
    }
    CHECK(widget(layout, "mood")->accessible_label == "What plays next: Everything");
  }
}

TEST_CASE("a long hidden name is cut and never pushes Undo out", "[ui][layout][messages]") {
  const std::string name = "Hidden: " + std::string(120, 'W');
  for (const Viewport& vp : ui::default_viewports()) {
    INFO("viewport=" << vp.name);
    const LayoutResult layout =
        ui::compute_layout(UiState{.message = ui::UiMessage::Hidden, .custom_message = name}, vp,
                           ui::default_input_mode(vp));
    CHECK(ui::lint_layout(layout).passed());
    const WidgetBox message = *widget(layout, "message");
    const WidgetBox text = *widget(layout, "message_text");
    const WidgetBox undo = *widget(layout, "undo");
    CHECK(text.label.starts_with("Hidden: W"));
    CHECK(text.label.ends_with("\xE2\x80\xA6"));
    CHECK(text.rect.x + text.rect.w <= undo.rect.x);
    CHECK(undo.label == "Undo");
    CHECK(undo.rect.x + undo.rect.w <= message.rect.x + message.rect.w + 0.5F);
    CHECK(message.rect.x >= 0.0F);
    CHECK(message.rect.x + message.rect.w <= static_cast<float>(vp.width));
  }
}

TEST_CASE("insets keep every control clear of cutouts and bars", "[ui][layout]") {
  for (Viewport vp : ui::default_viewports()) {
    if (vp.is_tv) {
      continue;
    }
    const float d = vp.density_scale;
    // Side insets leave the 320 dp the layout needs; narrower safe areas are scaled down. Phones
    // with gesture navigation have their own test below.
    const float side = std::clamp((static_cast<float>(vp.width) / d - 320.0F) / 2.0F, 0.0F, 20.0F);
    vp.insets = {.left = side * d, .top = 40.0F * d, .right = side * d, .bottom = 34.0F * d};
    for (const SceneSpec& scene : ui::default_scenes()) {
      INFO("viewport=" << vp.name << " scene=" << scene.id);
      const SceneEvaluation eval = ui::evaluate_scene(scene, vp);
      std::string failures;
      for (const ui::LintViolation& violation : eval.lint.violations) {
        failures += violation.widget_id + ": " + violation.message + "; ";
      }
      INFO(failures);
      CHECK(eval.lint.passed());
      for (const WidgetBox& w : eval.layout.widgets) {
        const float left = w.clip_rect ? std::max(w.rect.x, w.clip_rect->x) : w.rect.x;
        const float right = w.clip_rect
                                ? std::min(w.rect.x + w.rect.w, w.clip_rect->x + w.clip_rect->w)
                                : w.rect.x + w.rect.w;
        const float top = w.clip_rect ? std::max(w.rect.y, w.clip_rect->y) : w.rect.y;
        const float bottom = w.clip_rect
                                 ? std::min(w.rect.y + w.rect.h, w.clip_rect->y + w.clip_rect->h)
                                 : w.rect.y + w.rect.h;
        if (right > left && bottom > top) {
          CHECK(top >= vp.insets.top - 0.1F);
          if (eval.layout.drawer_rect.h > 0.0F && w.id.ends_with("_panel")) {
            continue; // The background of a drawer fills the insets below its content.
          }
          CHECK(left >= vp.insets.left - 0.1F);
          CHECK(right <= static_cast<float>(vp.width) - vp.insets.right + 0.1F);
          CHECK(bottom <= static_cast<float>(vp.height) - vp.insets.bottom + 0.1F);
        }
      }
    }
  }
  CHECK(ui::safe_area_insets(400, 800, 10, 20, 370, 750, 2.0F) ==
        ui::Insets{20.0F, 40.0F, 40.0F, 60.0F});
  CHECK(ui::safe_area_insets(400, 800, 0, 0, 0, 0, 2.0F) == ui::Insets{});
  CHECK(ui::safe_area_insets(0, 0, 0, 0, 10, 10, 2.0F) == ui::Insets{});
}

TEST_CASE("phones with gesture navigation keep full-size controls", "[ui][layout][lint]") {
  // Portrait 1080 px phones of 360, 393, and 411 dp. Only the status bar and the gesture bar take
  // room: the Back gesture areas at the sides are not part of the layout's insets.
  struct Phone {
    Viewport viewport;
    float stay_dp;
  };
  const std::array<Phone, 3> phones{
      {{{.name = "phone_360", .width = 1080, .height = 2400, .density_scale = 3.0F}, 64.0F},
       {{.name = "phone_393", .width = 1080, .height = 2400, .density_scale = 2.75F}, 76.0F},
       {{.name = "phone_411", .width = 1080, .height = 2400, .density_scale = 2.625F}, 76.0F}}};
  for (const Phone& phone : phones) {
    Viewport vp = phone.viewport;
    const float d = vp.density_scale;
    vp.insets = {.left = 0.0F, .top = 40.0F * d, .right = 0.0F, .bottom = 32.0F * d};
    for (const SceneSpec& scene : ui::default_scenes()) {
      INFO("viewport=" << vp.name << " scene=" << scene.id);
      CHECK(ui::evaluate_scene(scene, vp).lint.passed());
    }
    INFO("viewport=" << vp.name);
    const LayoutResult controls = controls_on(vp);
    CHECK(widget(controls, "play_pause_lock")->rect.w == Catch::Approx(phone.stay_dp * d));
  }
}

TEST_CASE("what is leaving is drawn in order, below what floats over it, and has no widgets",
          "[ui][layout]") {
  const auto picture = [](ui::Surface surface) {
    return std::make_shared<const std::vector<ui::DrawCmd>>(
        1U, ui::DrawRectCmd{
                .clip_rect = std::nullopt, .fill_rgba = {1, 2, 3, 255}, .surface = surface});
  };
  UiState state;
  state.screen = UiScreen::Mood;
  state.message = ui::UiMessage::Liked;
  const LayoutResult rest = controls_on(ui::mobile_viewport(), state);
  for (const ui::Surface surface :
       {ui::panel_surface(UiScreen::Controls), ui::panel_surface(UiScreen::Settings),
        ui::message_surface(UiScreen::Controls)}) {
    state.leaving[surface] = picture(surface);
  }
  const LayoutResult moving = controls_on(ui::mobile_viewport(), state);
  CHECK(moving.widgets.size() == rest.widgets.size());
  CHECK(moving.focused_id == rest.focused_id);
  std::vector<ui::Surface> order;
  for (const ui::DrawCmd& command : moving.draw_list.commands) {
    if (order.empty() || order.back() != ui::surface_of(command)) {
      order.push_back(ui::surface_of(command));
    }
  }
  CHECK(order == std::vector<ui::Surface>{
                     ui::panel_surface(UiScreen::Controls), ui::panel_surface(UiScreen::Mood),
                     ui::panel_surface(UiScreen::Settings), ui::message_surface(UiScreen::Controls),
                     ui::message_surface(UiScreen::Mood)});

  UiState bare;
  bare.leaving[ui::panel_surface(UiScreen::Controls)] =
      picture(ui::panel_surface(UiScreen::Controls));
  CHECK(bare.has_content());
  CHECK(controls_on(ui::mobile_viewport(), bare).draw_list.commands.size() == 1U);
}

TEST_CASE("below 320 dp the panel is laid out at 320 and scaled down", "[ui][layout]") {
  const LayoutResult at_320 = controls_on({"phone_s", 320, 640, 1.0F, false});
  const LayoutResult at_240 = controls_on({"phone_s", 240, 480, 1.0F, false});
  REQUIRE(at_240.widgets.size() == at_320.widgets.size());
  for (std::size_t i = 0; i < at_240.widgets.size(); ++i) {
    INFO(at_240.widgets[i].id);
    // Text boxes round to whole pixels.
    CHECK(at_240.widgets[i].rect.x == Catch::Approx(0.75F * at_320.widgets[i].rect.x).margin(1.0));
    CHECK(at_240.widgets[i].rect.w == Catch::Approx(0.75F * at_320.widgets[i].rect.w).margin(1.0));
    CHECK(at_240.widgets[i].rect.h == Catch::Approx(0.75F * at_320.widgets[i].rect.h).margin(1.0));
  }
  CHECK(ui::lint_layout(at_240).text_overflow_ok);
}

TEST_CASE("larger text never cuts the title of a sheet", "[ui][layout]") {
  for (const ui::UiScreen screen :
       {ui::UiScreen::Library, ui::UiScreen::Mood, ui::UiScreen::Settings}) {
    UiState state = library_state(numbered_visuals(3, "Visual "));
    state.screen = screen;
    for (const Viewport& vp : {ui::large_text_phone_viewport(), ui::narrow_phone_viewport()}) {
      INFO("viewport=" << vp.name << " screen=" << static_cast<int>(screen));
      Viewport large = vp;
      large.text_scale = 1.3F;
      const std::string_view header_id =
          screen == ui::UiScreen::Library ? "library_header" : "sheet_header";
      CHECK_FALSE(widget(controls_on(large, state), header_id)->label.ends_with("\xE2\x80\xA6"));
    }
  }
}

TEST_CASE("the large heart stays clear of the message and the panel", "[ui][layout]") {
  UiState state = ui::default_scenes().front().state;
  state.heart = true;
  state.message = ui::UiMessage::Liked;
  for (const Viewport& vp : ui::default_viewports()) {
    INFO("viewport=" << vp.name);
    const LayoutResult layout = controls_on(vp, state);
    const ui::Rect heart = widget(layout, "heart")->rect;
    CHECK(heart.y >= 0.0F);
    CHECK(heart.y + heart.h <= widget(layout, "message")->rect.y);
  }
}

TEST_CASE("folding keeps the open screen and moves it to the new shape", "[ui][layout]") {
  const UiState state = library_state(numbered_visuals(30, "Visual "));
  const LayoutResult open = controls_on(ui::foldable_viewport(), state);
  const LayoutResult closed = controls_on(ui::mobile_viewport(), state);
  CHECK(open.library_scroll.open);
  CHECK(closed.library_scroll.open);
  CHECK_FALSE(open.visual_covered);
  CHECK_FALSE(closed.visual_covered);
  CHECK(open.library_scroll.panel_rect.w == Catch::Approx(1968.0F));
  CHECK(closed.library_scroll.panel_rect.w == Catch::Approx(1080.0F));
}

namespace {

constexpr std::array<UiScreen, 6> kDrawerScreens{UiScreen::Library,  UiScreen::Mood,
                                                 UiScreen::Settings, UiScreen::SoundSource,
                                                 UiScreen::About,    UiScreen::License};

// Everything a drawer shows, with more visuals than fit.
UiState drawer_state(UiScreen screen, ui::Language language = ui::Language::English) {
  UiState state = library_state(numbered_visuals(32, "Preset "));
  state.screen = screen;
  state.language = language;
  state.microphone_supported = true;
  ui::AppInfo info{.version = "1.2.0"};
  std::string text;
  for (int i = 0; i < 80; ++i) {
    text += "Permission is hereby granted, free of charge, to any person obtaining a copy.\n\n";
  }
  info.licenses.push_back({.title = ui::words::kLicense,
                           .about = ui::words::kLicense,
                           .text = std::make_shared<const ui::LongText>(text)});
  state.app_info = std::make_shared<const ui::AppInfo>(std::move(info));
  return state;
}

} // namespace

TEST_CASE("Library scroll indicator measures and follows the visible fraction",
          "[ui][layout][library]") {
  for (const Viewport& vp :
       {Viewport{"phone", 360, 800, 1.0F, false}, Viewport{"desktop", 1280, 720, 1.0F, false}}) {
    INFO(vp.name);
    UiState state = library_state(numbered_visuals(12, "Preset "));
    const InputMode mode = ui::default_input_mode(vp);
    const LayoutResult top = ui::compute_layout(state, vp, mode);
    const auto& scroll = top.library_scroll;
    REQUIRE(scroll.max_scroll > 0.0F);
    const WidgetBox* track = find_widget_ptr(top, "sheet_scroll_track");
    REQUIRE(track != nullptr);
    CHECK(track->rect.w == 3.0F);
    CHECK(track->rect.x > scroll.grid_rect.x + scroll.grid_rect.w);
    CHECK(track->rect.y >= scroll.grid_rect.y);
    CHECK(track->rect.y + track->rect.h <= scroll.grid_rect.y + scroll.grid_rect.h);

    for (const float fraction : {0.0F, 0.5F, 1.0F}) {
      INFO(fraction);
      state.library_scroll_offset = fraction * scroll.max_scroll;
      const LayoutResult layout = ui::compute_layout(state, vp, mode);
      const WidgetBox* thumb = find_widget_ptr(layout, "sheet_scroll_thumb");
      REQUIRE(thumb != nullptr);
      const float expected_h = track->rect.h * scroll.grid_rect.h / scroll.content_height;
      CHECK(thumb->rect.h == Catch::Approx(expected_h));
      CHECK(thumb->rect.y ==
            Catch::Approx(track->rect.y + fraction * (track->rect.h - expected_h)));
      CHECK(thumb->rect.x == track->rect.x);
      CHECK(thumb->rect.w == track->rect.w);
      CHECK(track->passive);
      CHECK(thumb->passive);
      CHECK_FALSE(thumb->focusable);
      CHECK(thumb->accessible_label.empty());
    }

    state.visuals = numbered_visuals(474, "Preset ");
    state.library_scroll_offset = 0.0F;
    const LayoutResult long_list = ui::compute_layout(state, vp, mode);
    const WidgetBox* short_thumb = find_widget_ptr(long_list, "sheet_scroll_thumb");
    REQUIRE(short_thumb != nullptr);
    CHECK(short_thumb->rect.h == 24.0F);

    state.visuals.resize(1);
    const LayoutResult fits = ui::compute_layout(state, vp, mode);
    CHECK(find_widget_ptr(fits, "sheet_scroll_track") == nullptr);
    CHECK(find_widget_ptr(fits, "sheet_scroll_thumb") == nullptr);
  }
}

TEST_CASE("Scrollable sheets show an indicator in drawers and side panels",
          "[ui][layout][settings]") {
  for (const UiScreen screen :
       {UiScreen::Settings, UiScreen::About, UiScreen::SoundSource, UiScreen::License}) {
    INFO(static_cast<int>(screen));
    UiState state = drawer_state(screen);
    for (int i = 0; i < 12; ++i) {
      state.audio_output_devices.push_back({std::to_string(i), "Output " + std::to_string(i)});
    }
    for (const Viewport& vp :
         {Viewport{"phone", 360, 300, 1.0F, false}, Viewport{"desktop", 1280, 320, 1.0F, false}}) {
      INFO(vp.name);
      const LayoutResult layout = ui::compute_layout(state, vp, ui::default_input_mode(vp));
      REQUIRE(layout.settings_scroll.max_scroll > 0.0F);
      CHECK(find_widget_ptr(layout, "sheet_scroll_track") != nullptr);
      CHECK(find_widget_ptr(layout, "sheet_scroll_thumb") != nullptr);
    }

    const LayoutResult tv = ui::compute_layout(state, ui::tv_viewport(), InputMode::DPad);
    CHECK(find_widget_ptr(tv, "sheet_scroll_thumb") == nullptr);
  }
  const UiState library = drawer_state(UiScreen::Library);
  const LayoutResult tv = ui::compute_layout(library, ui::tv_viewport(), InputMode::DPad);
  CHECK(find_widget_ptr(tv, "sheet_scroll_thumb") == nullptr);
}

TEST_CASE("every sheet is a drawer on a touch screen and in a narrow window", "[ui][layout]") {
  const Viewport half{"half", 1080, 1200, 3.0F, false};
  std::vector<Viewport> touch = ui::default_viewports();
  touch.push_back(half);
  for (const UiScreen screen : kDrawerScreens) {
    INFO("screen=" << static_cast<int>(screen));
    for (const Viewport& vp : touch) {
      INFO("viewport=" << vp.name);
      CHECK(ui::is_drawer(screen, vp, InputMode::Touch) == !vp.is_tv);
    }
    // The same sizes with a mouse: only a narrow window follows the phone.
    CHECK(ui::is_drawer(screen, ui::mobile_viewport(), InputMode::Pointer));
    CHECK(ui::is_drawer(screen, half, InputMode::Pointer));
    CHECK_FALSE(ui::is_drawer(screen, ui::foldable_viewport(), InputMode::Pointer));
    CHECK_FALSE(ui::is_drawer(screen, ui::tablet_viewport(), InputMode::Pointer));
    CHECK_FALSE(ui::is_drawer(screen, ui::desktop_viewport(), InputMode::Pointer));
    CHECK_FALSE(ui::is_drawer(screen, ui::tv_viewport(), InputMode::DPad));
  }
  for (const UiScreen screen :
       {UiScreen::None, UiScreen::Controls, UiScreen::FirstRun, UiScreen::NoSound}) {
    CHECK_FALSE(ui::is_drawer(screen, ui::mobile_viewport(), InputMode::Touch));
  }
}

TEST_CASE("drawers share their height, handle, and place on every touch screen",
          "[ui][layout][lint]") {
  std::vector<Viewport> screens;
  for (const Viewport& vp : ui::default_viewports()) {
    if (ui::default_input_mode(vp) == InputMode::Touch) {
      screens.push_back(vp);
    }
  }
  screens.push_back(ui::mobile_viewport());
  screens.back().insets = {.left = 0.0F, .top = 120.0F, .right = 0.0F, .bottom = 72.0F};
  screens.push_back({"phone_half", 1080, 1200, 3.0F, false});
  screens.push_back({"phone_small_landscape", 1280, 720, 2.0F, false});
  for (Viewport vp : screens) {
    for (const float text_scale : {1.0F, 1.3F}) {
      vp.text_scale = text_scale;
      const float height = static_cast<float>(vp.height);
      const float width = static_cast<float>(vp.width);
      const float dp = vp.density_scale;
      const float safe_h = height - vp.insets.top - vp.insets.bottom;
      float library_top = 0.0F;
      for (const UiScreen screen : kDrawerScreens) {
        for (const ui::Language language : {ui::Language::English, ui::Language::Italian}) {
          INFO("viewport=" << vp.name << " bottom=" << vp.insets.bottom << " text=" << text_scale
                           << " screen=" << static_cast<int>(screen)
                           << " language=" << static_cast<int>(language));
          UiState state = drawer_state(screen, language);
          const LayoutResult layout = ui::compute_layout(state, vp, InputMode::Touch);
          CHECK(ui::lint_layout(layout).passed());
          const ui::Rect panel = layout.drawer_rect;
          CHECK(panel.x == 0.0F);
          CHECK(panel.w == width);
          CHECK(panel.y + panel.h == height); // It fills the inset below its content too.
          CHECK(layout.draw_list.drawers[ui::panel_surface(screen)] == panel.h);
          if (screen == UiScreen::Library) {
            library_top = panel.y;
          }
          const bool tall = screen != UiScreen::Mood && screen != UiScreen::SoundSource;
          CHECK((tall ? panel.y == library_top : panel.y >= library_top));

          // Room for a message above, and for a tap.
          CHECK(panel.y - vp.insets.top >= 64.0F * dp - 1.0F);
          if (safe_h >= 640.0F * dp) {
            CHECK(library_top == Catch::Approx(height * 0.25F).margin(1.0F));
          }

          const WidgetBox handle = *widget(layout, "drawer_handle");
          const WidgetBox close = *widget(layout, "close");
          CHECK(handle.passive);
          CHECK(handle.rect.x + handle.rect.w * 0.5F == Catch::Approx(width * 0.5F));
          CHECK(handle.rect.y > panel.y);
          CHECK(handle.rect.y + handle.rect.h <= close.rect.y);
          CHECK(close.accessible_label == ui::words::kClose.in(language));
          for (const WidgetBox& w : layout.widgets) {
            const bool cut = w.clip_rect.has_value();
            if (w.focusable && !cut) {
              INFO("widget=" << w.id);
              CHECK(w.rect.y >= panel.y);
              CHECK(w.rect.y + w.rect.h <= height - vp.insets.bottom + 0.5F);
            }
            if (w.focusable && screen != UiScreen::Library) { // Rows keep a readable width.
              INFO("widget=" << w.id);
              CHECK(w.rect.w <= 528.0F * dp + 0.5F);
              CHECK(w.rect.x >= (width - 560.0F * dp) * 0.5F);
              CHECK(w.rect.x + w.rect.w <= (width + 560.0F * dp) * 0.5F);
            }
          }

          state.message = ui::UiMessage::Liked;
          const LayoutResult with_message = ui::compute_layout(state, vp, InputMode::Touch);
          CHECK(ui::lint_layout(with_message).passed());
          const ui::Rect message = widget(with_message, "message")->rect;
          CHECK(message.y >= vp.insets.top - 0.5F);
          CHECK(message.y + message.h < panel.y);
        }
      }
    }
  }
}

TEST_CASE("the library fits more columns into a wider drawer", "[ui][layout][library]") {
  const UiState state = drawer_state(UiScreen::Library);
  const auto columns = [&state](const Viewport& vp, InputMode mode = InputMode::Touch) {
    const LayoutResult layout = ui::compute_layout(state, vp, mode);
    const ui::LibraryScrollInfo& scroll = layout.library_scroll;
    // Focus: Right walks the first row, and Down goes to the card below.
    const std::array<DPadKey, 1> right{DPadKey::Right};
    const std::array<DPadKey, 1> down{DPadKey::Down};
    std::string card = "library_card_0";
    for (std::size_t i = 1; i < scroll.columns; ++i) {
      card = ui::apply_dpad_sequence(layout, card, right);
      CHECK(card == ui::library_card_id(i));
      CHECK(widget(layout, card)->rect.y == widget(layout, "library_card_0")->rect.y);
    }
    CHECK(ui::apply_dpad_sequence(layout, card, right) == card);
    CHECK(ui::apply_dpad_sequence(layout, card, down) ==
          ui::library_card_id(2U * scroll.columns - 1U));
    const float card_w = widget(layout, "library_card_0")->rect.w / vp.density_scale;
    CHECK(card_w >= 138.0F);
    CHECK(card_w <= 270.0F);
    return scroll.columns;
  };
  CHECK(columns(ui::narrow_phone_viewport()) == 2U);
  CHECK(columns(ui::mobile_viewport()) == 2U);
  CHECK(columns(ui::foldable_viewport()) == 3U);
  CHECK(columns(ui::landscape_phone_viewport()) == 4U);
  CHECK(columns(ui::tablet_viewport()) == 3U);
  CHECK(columns(ui::landscape_tablet_viewport()) == 5U);
  CHECK(columns(ui::desktop_viewport(), InputMode::Pointer) == 2U); // The side panel.

  // From a card with nothing right below it, Down goes to the last one.
  UiState few = state;
  few.visuals.resize(4);
  few.library_cache.reset();
  const LayoutResult layout = ui::compute_layout(few, ui::foldable_viewport(), InputMode::Touch);
  const std::array<DPadKey, 1> down{DPadKey::Down};
  CHECK(ui::apply_dpad_sequence(layout, "library_card_2", down) == "library_card_3");
}

TEST_CASE("every button says what it does, and internals stay off the screen", "[ui][layout]") {
  for (const Viewport& vp : ui::default_viewports()) {
    for (const SceneSpec& scene : ui::default_scenes()) {
      INFO("viewport=" << vp.name << " scene=" << scene.id);
      for (const WidgetBox& w : ui::evaluate_scene(scene, vp).layout.widgets) {
        if (w.focusable) {
          CHECK_FALSE((w.label.empty() && w.accessible_label.empty()));
        }
        CHECK(w.id != "ban");
        CHECK(w.id != "engine_toggle");
        CHECK(w.id != "tier_badge");
        CHECK(w.label.find("AUDIO") == std::string::npos);
        CHECK(w.label.find("SPECTRAE") == std::string::npos);
        if (scene.id != "performance" && scene.state.screen != UiScreen::Settings) {
          CHECK(w.label.find("fps") == std::string::npos);
        }
      }
    }
  }
}

TEST_CASE("the performance readout names the sound source in words", "[ui][layout]") {
  UiState state;
  state.show_performance = true;
  state.fps = 120.0F;
  state.internal_scale = 1.0F;
  for (const auto& [label, words] :
       {std::pair{"AUDIO: PULSE MONITOR", "system sound"},
        std::pair{"AUDIO: VISUALIZER(0)", "system sound"},
        std::pair{"AUDIO: MICROPHONE", "microphone"}, std::pair{"AUDIO: SYNTHETIC", "demo beat"},
        std::pair{"AUDIO: BEAT.WAV", "audio file"}, std::pair{"AUDIO: NONE", "no sound"}}) {
    state.audio_source_label = label;
    const LayoutResult layout = controls_on(ui::desktop_viewport(), state);
    CHECK(widget(layout, "perf_text")->label == std::string("120 fps, scale 1.00, ") + words);
    CHECK(widget(layout, "perf_pill")->rect.x < 100.0F);
    CHECK(widget(layout, "perf_pill")->rect.y < 100.0F);
  }
  state.show_performance = false;
  CHECK(controls_on(ui::desktop_viewport(), state).widgets.empty());
}

TEST_CASE("panels slide and fade, messages fade, and nothing else moves", "[ui][raster]") {
  const Viewport phone = ui::mobile_viewport();
  const LayoutResult layout = controls_on(phone);
  const ui::DrawList& list = layout.draw_list;
  REQUIRE_FALSE(list.commands.empty());
  const auto surfaces = [](const ui::DrawList& drawn) {
    std::set<ui::Surface> found;
    for (const ui::DrawCmd& command : drawn.commands) {
      found.insert(ui::surface_of(command));
    }
    return found;
  };
  using Surfaces = std::set<ui::Surface>;
  CHECK(surfaces(list) == Surfaces{ui::panel_surface(UiScreen::Controls)});
  CHECK(list.slide_distance == 18.0F * 3.0F);

  const auto render = [&list](float shown) {
    ui::RgbaImage image = ui::make_solid_image(list.width, list.height, {0, 0, 0, 0});
    ui::rasterize_draw_list(image, list, 1.0F, 1.0F,
                            {.animation = {.reveals = ui::all_revealed(shown)}});
    return image;
  };
  const auto first_row = [](const ui::RgbaImage& image) {
    for (std::size_t i = 3; i < image.rgba.size(); i += 4U) {
      if (image.rgba[i] != 0U) {
        return std::pair{(i / 4U) / image.width, image.rgba[i]};
      }
    }
    return std::pair{std::size_t{0}, std::uint8_t{0}};
  };
  const auto [full_y, full_alpha] = first_row(render(1.0F));
  const auto [half_y, half_alpha] = first_row(render(0.5F));
  CHECK(half_y == full_y + 27U);
  CHECK(half_alpha < full_alpha);
  CHECK(first_row(render(0.0F)).second == 0U);

  // The library's drawer moves its whole height and keeps its color, also while it leaves.
  UiState drawer{.screen = UiScreen::Library};
  const auto draw = [&phone](const UiState& shown, float reveal) {
    const ui::DrawList drawn = ui::compute_layout(shown, phone, ui::InputMode::Touch).draw_list;
    ui::AnimationValues animation;
    animation.reveals[ui::panel_surface(UiScreen::Library)] = reveal;
    animation.reveals[ui::panel_surface(UiScreen::Controls)] = 0.0F;
    ui::RgbaImage image = ui::make_solid_image(drawn.width, drawn.height, {0, 0, 0, 0});
    ui::rasterize_draw_list(image, drawn, 1.0F, 1.0F, {.animation = animation});
    return image;
  };
  const auto alpha_at = [](const ui::RgbaImage& image, std::uint32_t y) {
    return image.rgba[(std::size_t{y} * image.width + 100U) * 4U + 3U];
  };
  UiState leaving{.screen = UiScreen::Controls};
  leaving.leaving[ui::panel_surface(UiScreen::Library)] =
      std::make_shared<const std::vector<ui::DrawCmd>>(
          ui::compute_layout(drawer, phone, ui::InputMode::Touch).draw_list.commands);
  for (const UiState& shown : {drawer, leaving}) {
    const ui::RgbaImage half = draw(shown, 0.5F); // 1800 px high: from 600, now from 1500.
    CHECK(alpha_at(half, 1498U) == 0U);
    CHECK(alpha_at(half, 1502U) == 255U);
    CHECK(alpha_at(half, 2399U) == 255U);
    CHECK(first_row(draw(shown, 0.0F)).second == 0U);
    CHECK(first_row(draw(shown, 1.0F)).first == 600U);
  }

  // The performance readout and the heart stay where they are.
  UiState state;
  state.show_performance = true;
  state.message = ui::UiMessage::Hidden;
  state.custom_message = "Hidden: molten glass wrap";
  state.heart = true;
  for (const UiScreen screen : {UiScreen::None, UiScreen::Library}) {
    state.screen = screen;
    CHECK(surfaces(ui::compute_layout(state, phone, ui::InputMode::Touch).draw_list) ==
          Surfaces{ui::kStill, ui::panel_surface(screen), ui::message_surface(screen)});
  }
}

TEST_CASE("What plays next is as high as its content, and a right panel on desktop",
          "[ui][layout][mood]") {
  const UiState state{
      .screen = UiScreen::Mood,
      .pool = core::PlaybackPool::Calm,
      .interval_seconds = 60,
      .mood_thumbnails = {"thumbs/calm.jpg", "thumbs/flow.jpg", "thumbs/wild.jpg"},
  };

  const LayoutResult phone = controls_on(ui::mobile_viewport(), state);
  const ui::Rect phone_panel = widget(phone, "sheet_panel")->rect;
  CHECK(phone_panel.x == Catch::Approx(0.0F));
  CHECK(phone_panel.w == Catch::Approx(static_cast<float>(ui::mobile_viewport().width)));
  CHECK(phone_panel.y > 0.0F);
  CHECK(phone_panel.y + phone_panel.h - widget(phone, "sheet_panel")->corner_radius ==
        Catch::Approx(static_cast<float>(ui::mobile_viewport().height)));

  for (const Viewport& vp : {ui::desktop_viewport(), ui::foldable_viewport()}) {
    INFO("viewport=" << vp.name);
    const LayoutResult layout = ui::compute_layout(state, vp, InputMode::Pointer);
    const ui::Rect panel = widget(layout, "sheet_panel")->rect;
    CHECK(panel.x > 0.0F);
    CHECK(panel.w <= static_cast<float>(vp.width) * 0.5F + 0.1F);
    CHECK(panel.y + panel.h < static_cast<float>(vp.height));
  }

  CHECK(widget(phone, "sheet_header")->label == "What plays next");
  CHECK(widget(phone, "pace_label")->label == "Change visual every");
  // A saved pace that no part offers is named in the label.
  for (const auto& [seconds, label] :
       {std::pair{45, "Change visual every: 45 s"}, std::pair{150, "Change visual every: 150 s"},
        std::pair{600, "Change visual every: 10 min"}}) {
    UiState custom = state;
    custom.interval_seconds = seconds;
    CHECK(widget(controls_on(ui::mobile_viewport(), custom), "pace_label")->label == label);
  }
  const WidgetBox calm = *widget(phone, "mood_calm");
  const WidgetBox flow = *widget(phone, "mood_flow");
  const WidgetBox wild = *widget(phone, "mood_wild");
  CHECK(calm.image_key == "thumbs/calm.jpg");
  CHECK(flow.image_key == "thumbs/flow.jpg");
  CHECK(wild.image_key == "thumbs/wild.jpg");
  CHECK(calm.active);
  CHECK(calm.border_rgba.r == ui::default_dark_theme().accent.r);
  CHECK(calm.border_width > 0.0F);
  CHECK_FALSE(flow.active);
  CHECK(flow.border_width == 0.0F);
  CHECK_FALSE(wild.active);
  const auto images = commands_of<ui::DrawImageCmd>(phone.draw_list);
  REQUIRE(images.size() == 3U);
  CHECK(images[0].key == "thumbs/calm.jpg");
  CHECK(images[1].key == "thumbs/flow.jpg");
  CHECK(images[2].key == "thumbs/wild.jpg");

  CHECK_FALSE(widget(phone, "pool_everything")->active);
  CHECK_FALSE(widget(phone, "pool_liked")->active);
  CHECK(widget(phone, "pace_60")->active);
  CHECK(widget(phone, "pace_60")->border_rgba.g == ui::default_dark_theme().accent.g);
  CHECK(widget(phone, "pace_60")->bg_rgba.a == 0U);
  CHECK(widget(phone, "pace_20")->border_width == 0.0F);
  CHECK_FALSE(widget(phone, "pace_20")->active);

  // Non-standard stored interval leaves every switch part unselected.
  UiState custom = state;
  custom.pool = core::PlaybackPool::Everything;
  custom.interval_seconds = 45;
  const LayoutResult custom_layout = controls_on(ui::desktop_viewport(), custom);
  CHECK(widget(custom_layout, "pool_everything")->active);
  CHECK(widget(custom_layout, "pool_everything")->border_width > 0.0F);
  for (const std::string_view id : {"pace_10", "pace_20", "pace_60", "pace_300"}) {
    CHECK_FALSE(widget(custom_layout, id)->active);
    CHECK(widget(custom_layout, id)->bg_rgba.a == 0U);
  }
}

TEST_CASE("empty pool messages stay clear of What plays next", "[ui][layout][mood]") {
  for (const ui::UiMessage msg : {ui::UiMessage::LikedPoolEmpty, ui::UiMessage::MoodPoolEmpty}) {
    const UiState state{.screen = UiScreen::Mood, .message = msg};
    for (const Viewport& vp : ui::default_viewports()) {
      INFO("viewport=" << vp.name << " msg=" << static_cast<int>(msg));
      const LayoutResult layout = controls_on(vp, state);
      CHECK(ui::lint_layout(layout).passed());
      const ui::Rect sheet = widget(layout, "sheet_panel")->rect;
      const ui::Rect pill = widget(layout, "message")->rect;
      const bool separated_x = pill.x + pill.w <= sheet.x || sheet.x + sheet.w <= pill.x;
      const bool separated_y = pill.y + pill.h <= sheet.y || sheet.y + sheet.h <= pill.y;
      CHECK((separated_x || separated_y));
    }
  }
}

TEST_CASE("Never show this preset again is a button beside the heart in every size",
          "[ui][layout][lint][hidden]") {
  std::vector<Viewport> viewports = ui::default_viewports();
  for (const std::uint32_t w : {320U, 360U, 390U, 599U, 640U, 680U, 740U, 851U, 915U, 1280U}) {
    for (const std::uint32_t h : {320U, 360U, 420U, 800U}) {
      for (const float text : {1.0F, 1.3F}) {
        viewports.push_back({.name = "phone_" + std::to_string(w) + "x" + std::to_string(h),
                             .width = w,
                             .height = h,
                             .text_scale = text});
      }
    }
  }
  UiState state = ui::default_scenes().front().state;
  for (const Viewport& vp : viewports) {
    INFO(vp.name << " text " << vp.text_scale);
    state.can_hide = true;
    const LayoutResult layout = controls_on(vp, state);
    CHECK(ui::lint_layout(layout).passed());
    const WidgetBox hide = *widget(layout, "hide");
    const ui::Rect like = widget(layout, "favorite")->rect;
    CHECK(hide.accessible_label == "Never show this preset again");
    CHECK(hide.icon == ui::IconId::Hide);
    CHECK(hide.rect.h == like.h);
    CHECK(hide.rect.w >= 48.0F * vp.density_scale);
    const float gap = like.x - hide.rect.x - hide.rect.w;
    CHECK(gap >= (vp.is_tv ? 9.9F : 11.9F) * vp.density_scale);
    if (!vp.is_tv) {
      const ui::Rect name = widget(layout, "preset_title")->rect;
      CHECK((name.x + name.w <= hide.rect.x || name.y >= hide.rect.y + hide.rect.h));
      CHECK(name.w >= 100.0F * vp.density_scale);
      CHECK(hide.rect.x >= widget(layout, "transport_dock")->rect.x);
    }

    // Left out when there is nothing to hide, not dimmed.
    state.can_hide = false;
    const LayoutResult without = controls_on(vp, state);
    CHECK_FALSE(widget(without, "hide").has_value());
    CHECK(ui::lint_layout(without).passed());
  }
  // The heart does not move into the place of the button that is gone.
  for (const Viewport& vp : {ui::mobile_viewport(), ui::narrow_phone_viewport(),
                             ui::foldable_viewport(), ui::desktop_viewport()}) {
    state.can_hide = true;
    const ui::Rect with = widget(controls_on(vp, state), "favorite")->rect;
    state.can_hide = false;
    CHECK(widget(controls_on(vp, state), "favorite")->rect.x == with.x);
  }
}

TEST_CASE("on TV the button without a word is spelled out while it has the focus", "[ui][tv]") {
  UiState state = ui::default_scenes().front().state;
  const auto layout = [&state] {
    return ui::compute_layout(state, ui::tv_viewport(), InputMode::DPad);
  };
  CHECK(widget(layout(), "preset_author").has_value());
  CHECK_FALSE(widget(layout(), "hide_hint").has_value());
  state.focused_id = "hide";
  CHECK(widget(layout(), "hide_hint")->label == "Never show this preset again");
  CHECK_FALSE(widget(layout(), "preset_author").has_value());
}

TEST_CASE("the Hidden chip lists the hidden visuals and the other chips do not",
          "[ui][layout][library][hidden]") {
  UiState state = library_state(numbered_visuals(500, "V"));
  for (std::size_t i = 0; i < 40; ++i) {
    state.visuals[i * 3].hidden = true;
    state.visuals[i * 3].liked = true;
  }
  const ui::LibraryCounts counts = ui::count_library_visuals(state.visuals);
  CHECK(counts.all == 460U);
  CHECK(counts.liked == 0U);
  CHECK(counts.flow == 460U);
  CHECK(counts.hidden == 40U);
  for (const Viewport& vp : ui::default_viewports()) {
    if (vp.is_tv) {
      continue;
    }
    for (const bool cached : {false, true}) {
      INFO(vp.name << " cached " << cached);
      const auto list = [&](ui::LibraryFilter filter) {
        state.library_filter = filter;
        state.library_cache = cached ? ui::build_library_cache(state.visuals, filter) : nullptr;
        return controls_on(vp, state);
      };
      const LayoutResult all = list(ui::LibraryFilter::All);
      CHECK(widget(all, "library_chip_all")->label == "All 460");
      CHECK(widget(all, "library_chip_hidden")->label == "Hidden 40");
      CHECK(widget(all, "library_name_0")->label == "V1");
      CHECK_FALSE(widget(all, "library_restore_all").has_value());
      CHECK_FALSE(widget(all, "library_restore_0").has_value());

      state.focused_id = "library_card_0";
      const LayoutResult hidden = list(ui::LibraryFilter::Hidden);
      CHECK(ui::lint_layout(hidden).passed());
      CHECK(hidden.library_scroll.filtered_count == 40U);
      CHECK(hidden.library_scroll.max_scroll > 0.0F);
      CHECK(widget(hidden, "library_name_0")->label == "V0");
      CHECK(widget(hidden, "library_name_1")->label == "V3");
      CHECK(widget(hidden, "library_restore_0")->label == "Restore");
      CHECK(widget(hidden, "library_card_1")->accessible_label == "Restore, V3, liked");
      const ui::Rect restore = widget(hidden, "library_restore_all")->rect;
      CHECK(restore.y + restore.h <= hidden.library_scroll.grid_rect.y);
      CHECK(restore.y >= hidden.library_scroll.chips_rect.y + hidden.library_scroll.chips_rect.h);

      // Chips, Restore all, and cards are one press apart.
      const auto go = [&hidden](std::string from, DPadKey key) {
        const std::array<DPadKey, 1> keys{key};
        return ui::apply_dpad_sequence(hidden, std::move(from), keys);
      };
      CHECK(go("library_chip_hidden", DPadKey::Down) == "library_restore_all");
      CHECK(go("library_restore_all", DPadKey::Up) == "library_chip_hidden");
      CHECK(go("library_restore_all", DPadKey::Down) == "library_card_0");
      CHECK(go("library_card_1", DPadKey::Up) == "library_restore_all");
      CHECK(go("library_restore_all", DPadKey::Back) == "close");
    }
  }
  // No row of the TV library has them.
  for (const ui::TvRowItems& row : ui::tv_rows(state.visuals, ui::LibraryFilter::All)) {
    for (const std::size_t i : row.items) {
      CHECK_FALSE(state.visuals[i].hidden);
    }
  }
}

TEST_CASE("an empty Hidden list names the button that fills it", "[ui][layout][library][hidden]") {
  UiState state = library_state(numbered_visuals(4, "V"));
  state.library_filter = ui::LibraryFilter::Hidden;
  for (const Viewport& vp : ui::default_viewports()) {
    if (vp.is_tv) {
      continue;
    }
    INFO(vp.name);
    const LayoutResult layout = controls_on(vp, state);
    CHECK(ui::lint_layout(layout).passed());
    std::string text;
    for (const WidgetBox& w : layout.widgets) {
      if (w.id.starts_with("library_empty") && !w.label.empty()) {
        text += (text.empty() ? "" : " ") + w.label;
      }
    }
    CHECK(text.find("\"Never show this preset again\"") != std::string::npos);
    CHECK(widget(layout, "library_empty_icon")->icon == ui::IconId::Hide);
    CHECK_FALSE(widget(layout, "library_restore_all").has_value());
  }
}

// Only TV has the row Hidden visuals: elsewhere the library lists them.
TEST_CASE("Settings rows with nothing to act on say why and have no button",
          "[ui][layout][settings]") {
  // Restored: its Undo is over Settings while nothing is hidden.
  for (const ui::UiMessage message : {ui::UiMessage::None, ui::UiMessage::Restored}) {
    for (const Viewport& vp : ui::default_viewports()) {
      INFO("viewport=" << vp.name << " restored=" << (message == ui::UiMessage::Restored));
      UiState state{.screen = UiScreen::Settings,
                    .message = message,
                    .custom_message = "Restored 2 visuals",
                    .settings_scroll_offset = 100000.0F};
      const LayoutResult nothing = controls_on(vp, state);
      CHECK_FALSE(widget(nothing, "settings_export_liked").has_value());
      CHECK_FALSE(widget(nothing, "settings_restore_hidden").has_value());
      CHECK(widget(nothing, "settings_export_liked_subtitle")->label == "Nothing liked yet");
      const auto none_hidden = widget(nothing, "settings_restore_hidden_subtitle");
      CHECK(none_hidden.has_value() == vp.is_tv);
      CHECK((!vp.is_tv || none_hidden->label == "None hidden"));
      CHECK(ui::lint_layout(nothing).passed());

      CHECK(widget(nothing, "settings_add_visuals").has_value());
      CHECK(widget(nothing, "settings_add_visuals_subtitle")->label == ".milk files or a .zip");

      state.import_supported = false;
      const LayoutResult no_import = controls_on(vp, state);
      CHECK_FALSE(widget(no_import, "settings_add_visuals").has_value());
      CHECK(widget(no_import, "settings_add_visuals_subtitle")->label == "Works only with OpenGL");
      CHECK(ui::lint_layout(no_import).passed());
      state.import_supported = true;

      state.liked_count = 1; // Only Spectrum bars.
      const LayoutResult built_in = controls_on(vp, state);
      CHECK_FALSE(widget(built_in, "settings_export_liked").has_value());
      CHECK(widget(built_in, "settings_export_liked_subtitle")->label ==
            "Built-in visuals have no file");
      CHECK(ui::lint_layout(built_in).passed());

      state.liked_count = 2;
      state.exportable_count = 1;
      state.hidden_count = 1;
      const LayoutResult active = controls_on(vp, state);
      CHECK(widget(active, "settings_export_liked").has_value());
      CHECK(widget(active, "settings_restore_hidden").has_value() == vp.is_tv);
    }
  }
}

TEST_CASE("a message over Settings stays clear of its header and its close button",
          "[ui][layout][settings]") {
  const UiState state{.screen = UiScreen::Settings,
                      .message = ui::UiMessage::Restored,
                      .custom_message = "Restored 1234 visuals",
                      .settings_scroll_offset = 10000.0F};
  std::vector<Viewport> viewports = ui::default_viewports();
  viewports.push_back({"phone_low", 1080, 720, 3.0F, false}); // No room for it above the drawer.
  for (const Viewport& vp : viewports) {
    INFO("viewport=" << vp.name);
    const LayoutResult layout = controls_on(vp, state);
    CHECK(ui::lint_layout(layout).passed());
    const ui::Rect message = widget(layout, "message")->rect;
    const ui::Rect panel = layout.settings_scroll.panel_rect;
    const bool beside = message.x + message.w <= panel.x || message.y + message.h <= panel.y;
    CHECK(widget(layout, "message_back").has_value() == (vp.name == "phone_low"));
    CHECK((beside || message.y >= panel.y + panel.h * 0.5F));
    CHECK(message.y + message.h <= static_cast<float>(vp.height) - vp.insets.bottom);
  }
}

TEST_CASE("Settings screen shows every row and lints across viewports", "[ui][layout][settings]") {
  const UiState base{
      .screen = UiScreen::Settings,
      .pool = core::PlaybackPool::Calm,
      .interval_seconds = 60,
      .hidden_count = 3,
      .bass_reaction_percent = 140,
      .fps = 120.0F,
      .internal_scale = 0.75F,
      .audio_source_label = "AUDIO: VISUALIZER(0)",
  };
  for (const Viewport& vp : ui::default_viewports()) {
    INFO("viewport=" << vp.name);
    const LayoutResult top = controls_on(vp, base);
    CHECK(ui::lint_layout(top).passed());
    CHECK(top.settings_scroll.open);
    CHECK(widget(top, "sheet_header")->label == "Settings");
    CHECK(widget(top, "settings_listening_title")->label == "Listening to");
    CHECK(widget(top, "settings_bass_title")->label == "Reaction to bass");
    CHECK(widget(top, "settings_bass_value")->label == "140%");
    CHECK(widget(top, "settings_mood_title")->label == "What plays next");
    CHECK(widget(top, "settings_mood_subtitle")->label == "Calm, every 1 min");
    CHECK(widget(top, "settings_skip_flashing_title")->label == "Skip flashing visuals");
    CHECK(widget(top, "settings_keep_clean_title")->label == "Keep the screen clean");
    CHECK_FALSE(widget(top, "settings_style_title").has_value());
    CHECK(widget(top, "settings_add_visuals_title")->label == "Add visuals");
    CHECK(widget(top, "settings_export_liked_title")->label == "Export liked");
    if (vp.is_tv) {
      CHECK(widget(top, "settings_restore_hidden_title")->label == "Hidden visuals");
      CHECK(widget(top, "settings_restore_hidden_subtitle")->label == "3 hidden");
    }
    CHECK(widget(top, "settings_performance_title")->label == "Performance readout");
    CHECK(widget(top, "settings_performance_subtitle")->label ==
          "120 fps, scale 0.75, system sound");

    CHECK_FALSE(widget(top, "settings_vsync_title").has_value());
    CHECK(widget(top, "settings_frame_limit_title")->label == "Frame limit");
    CHECK(widget(top, "frame_limit_none")->active);
    CHECK_FALSE(widget(top, "frame_limit_60")->active);
    // Every limit of core has its button, left to right, and none overlaps the next.
    float right_edge = 0.0F;
    for (std::size_t i = 0; i < core::kFrameLimits.size(); ++i) {
      const ui::FrameLimitChoice& choice = ui::kFrameLimitChoices[i];
      CHECK(choice.fps == core::kFrameLimits[i]);
      const auto button = widget(top, choice.id);
      REQUIRE(button.has_value());
      CHECK(button->label == choice.label.in(ui::Language::English)); // Not cut short.
      CHECK(button->accessible_label ==
            "Frame limit, " + std::string(choice.label.in(ui::Language::English)));
      CHECK(button->rect.x >= right_edge - 0.5F);
      // One text size for all, also where they shrink.
      CHECK(button->text_density ==
            Catch::Approx(widget(top, "frame_limit_none")->text_density).epsilon(0.01));
      right_edge = button->rect.x + button->rect.w;
    }
    CHECK(widget(top, "settings_about_title")->label == "About");

    // Scrolled end also passes all lint rules.
    UiState scrolled_state = base;
    scrolled_state.settings_scroll_offset = top.settings_scroll.max_scroll;
    const LayoutResult bottom = controls_on(vp, scrolled_state);
    CHECK(ui::lint_layout(bottom).passed());
    CHECK(bottom.settings_scroll.scroll_offset == Catch::Approx(top.settings_scroll.max_scroll));
  }
}

TEST_CASE("Settings subtitles wrap instead of being cut at large text", "[ui][layout][settings]") {
  const UiState state{.screen = UiScreen::Settings};
  for (const Viewport& vp : {ui::large_text_phone_viewport(), ui::narrow_phone_viewport()}) {
    INFO("viewport=" << vp.name);
    const LayoutResult layout = controls_on(vp, state);
    CHECK(ui::lint_layout(layout).passed());
    for (const auto& [id, text] :
         {std::pair{"settings_skip_flashing", "Leaves out most fast, strobing ones"},
          std::pair{"settings_keep_clean", "No messages while controls are hidden"}}) {
      INFO(id);
      std::string shown = widget(layout, std::string(id) + "_subtitle")->label;
      if (const auto second = widget(layout, std::string(id) + "_subtitle_1")) {
        shown += " " + second->label;
      }
      CHECK(shown == text);
    }
  }
}

TEST_CASE("Settings Listening to row reflects permission loss and fallback source",
          "[ui][layout][settings]") {
  // Missing microphone permission.
  UiState no_perm{
      .screen = UiScreen::Settings,
      .audio_permission_missing = true,
      .audio_source_label = "AUDIO: NONE",
  };
  const LayoutResult missing = controls_on(ui::mobile_viewport(), no_perm);
  CHECK(widget(missing, "settings_listening_subtitle")->label == "No microphone access");
  CHECK(widget(missing, "settings_listening")->label == "Allow");
  CHECK(ui::lint_layout(missing).passed());

  // Android fallback from the microphone to Visualizer(0).
  UiState android_fallback{
      .screen = UiScreen::Settings,
      .audio_source_label = "AUDIO: VISUALIZER(0)",
      .audio_status_banner = "Visualizer API active",
  };
  const LayoutResult fb_layout = controls_on(ui::mobile_viewport(), android_fallback);
  CHECK(widget(fb_layout, "settings_listening_subtitle")->label ==
        "This device (Visualizer API active)");
  CHECK(widget(fb_layout, "settings_listening")->label == "Change");

  // Desktop fallback from live capture to synthetic demo beat.
  UiState desktop_fallback{
      .screen = UiScreen::Settings,
      .audio_source_label = "AUDIO: SYNTHETIC",
      .audio_status_banner = "NO LIVE AUDIO - PLAYING TEST SIGNAL",
  };
  const LayoutResult d_fb =
      ui::compute_layout(desktop_fallback, ui::desktop_viewport(), InputMode::Pointer);
  CHECK(widget(d_fb, "settings_listening_subtitle")->label == "System default (using demo beat)");
}

TEST_CASE("SoundSource sheet lists Android or desktop options and passes lint",
          "[ui][layout][settings]") {
  const UiState android_state{.screen = UiScreen::SoundSource, .microphone_supported = true};
  const LayoutResult android_layout = controls_on(ui::mobile_viewport(), android_state);
  CHECK(ui::lint_layout(android_layout).passed());
  CHECK(widget(android_layout, "sheet_header")->label == "Listening to");
  CHECK(widget(android_layout, "sound_device_0_title")->label == "This device");
  CHECK(widget(android_layout, "sound_microphone_title")->label == "Microphone");
  CHECK(widget(android_layout, "sound_demo_beat_title")->label == "Demo beat");

  UiState desktop_state{
      .screen = UiScreen::SoundSource,
      .output_device = "hdmi",
      .audio_output_devices = {{.id = "hdmi", .label = "HDMI Output"},
                               {.id = "phones", .label = "Headphones"}},
  };
  const LayoutResult desktop_layout =
      ui::compute_layout(desktop_state, ui::desktop_viewport(), InputMode::Pointer);
  CHECK(ui::lint_layout(desktop_layout).passed());
  CHECK(widget(desktop_layout, "sound_device_0_title")->label == "System default");
  CHECK(widget(desktop_layout, "sound_device_1_title")->label == "HDMI Output");
  CHECK(widget(desktop_layout, "sound_device_1")->active);
  CHECK(widget(desktop_layout, "sound_device_2_title")->label == "Headphones");
  CHECK(widget(desktop_layout, "sound_microphone") == std::nullopt);
  CHECK(widget(desktop_layout, "sound_microphone_title") == std::nullopt);
  CHECK(widget(desktop_layout, "sound_demo_beat_title")->label == "Demo beat");
}

TEST_CASE("Listening to scrolls when its rows do not fit", "[ui][layout][settings]") {
  UiState state{.screen = UiScreen::SoundSource};
  for (int i = 1; i <= 12; ++i) {
    state.audio_output_devices.push_back(
        {.id = std::to_string(i), .label = "Output " + std::to_string(i)});
  }
  const auto at = [&](float offset) {
    state.sound_source_scroll_offset = offset;
    return ui::compute_layout(state, ui::desktop_viewport(), InputMode::Pointer);
  };
  const LayoutResult top = at(0.0F);
  const ui::SettingsScrollInfo& info = top.settings_scroll;
  REQUIRE(info.open);
  REQUIRE(info.max_scroll > 0.0F);
  CHECK(info.title == "Listening to");
  CHECK(info.item_stride > 0.0F);
  const float view_bottom = info.content_rect.y + info.content_rect.h;
  CHECK(widget(top, "sound_demo_beat")->rect.y > view_bottom);

  const LayoutResult bottom = at(1e6F);
  CHECK(ui::lint_layout(bottom).passed());
  CHECK(bottom.settings_scroll.scroll_offset == info.max_scroll);
  const ui::Rect last = widget(bottom, "sound_demo_beat")->rect;
  CHECK(last.y + last.h < view_bottom);
  CHECK(last.y + last.h == Catch::Approx(view_bottom - 16.0F));
  CHECK(at(std::numeric_limits<float>::quiet_NaN()).settings_scroll.scroll_offset == 0.0F);

  // A list that fits has nothing to scroll.
  state.audio_output_devices.clear();
  const LayoutResult fits = at(50.0F);
  CHECK(fits.settings_scroll.max_scroll == 0.0F);
  CHECK(find_widget_ptr(fits, "sheet_scroll_thumb") == nullptr);
  for (const ui::Viewport& vp :
       {ui::mobile_viewport(), ui::foldable_viewport(), ui::tv_viewport()}) {
    CHECK(controls_on(vp, state).settings_scroll.max_scroll == 0.0F);
  }
}

TEST_CASE("bottom sheets run into the screen edge without rounded lower corners", "[ui][layout]") {
  ui::Viewport phone = ui::mobile_viewport();
  phone.insets.bottom = 72.0F;
  const float width = static_cast<float>(phone.width);
  const float height = static_cast<float>(phone.height);
  for (const UiScreen screen : {UiScreen::Mood, UiScreen::SoundSource}) {
    const LayoutResult layout = controls_on(phone, {.screen = screen});
    const WidgetBox panel = *widget(layout, "sheet_panel");
    CHECK(panel.rect.x == 0.0F);
    CHECK(panel.rect.w == width);
    CHECK(panel.corner_radius > 0.0F);
    // The curve of the lower corners starts at the edge of the screen, and is cut off there.
    CHECK(panel.rect.y + panel.rect.h - panel.corner_radius == Catch::Approx(height));
    CHECK(panel.clip_rect->h == height);
    for (const WidgetBox& w : layout.widgets) {
      if (w.focusable) {
        CHECK(w.rect.y + w.rect.h <= height - phone.insets.bottom);
      }
    }
  }
}

TEST_CASE("TV screens use only the TV type sizes, uncut and apart", "[ui][layout][tv]") {
  // 22 dp, the smallest TV style. What must fit a fixed space may shrink, but not to phone sizes.
  constexpr float kSmallestLineDp = 24.0F;
  for (const ui::SceneSpec& scene : ui::default_scenes()) {
    CAPTURE(scene.id);
    const LayoutResult layout = ui::evaluate_scene(scene, ui::tv_viewport()).layout;
    std::vector<std::pair<std::string, ui::Rect>> texts;
    for (const WidgetBox& w : layout.widgets) {
      if (!w.visible || w.label.empty()) {
        continue;
      }
      CAPTURE(w.id, w.label);
      CHECK(w.text_style >= ui::TextStyle::TvTitle);
      const float line = ui::line_height(w.text_style, w.text_density);
      CHECK(line >= kSmallestLineDp * layout.viewport.density_scale);
      const bool names_a_visual =
          scene.id == "long_names" || scene.id == "message_hidden_long" || w.id.starts_with("tv_");
      if (!names_a_visual) {
        CHECK_FALSE(w.label.ends_with("\xE2\x80\xA6"));
      }
      // Where the words are drawn, cut to what shows.
      const float x = w.center_text ? w.rect.x + (w.rect.w - w.text_width_px) * 0.5F : w.rect.x;
      ui::Rect ink{x, w.rect.y + (w.rect.h - line) * 0.5F, w.text_width_px, line};
      if (w.clip_rect.has_value()) {
        const float right = std::min(ink.x + ink.w, w.clip_rect->x + w.clip_rect->w);
        const float bottom = std::min(ink.y + ink.h, w.clip_rect->y + w.clip_rect->h);
        ink.x = std::max(ink.x, w.clip_rect->x);
        ink.y = std::max(ink.y, w.clip_rect->y);
        ink.w = right - ink.x;
        ink.h = bottom - ink.y;
      }
      if (ink.w > 0.0F && ink.h > 0.0F) {
        texts.emplace_back(w.id, ink);
      }
    }
    for (std::size_t a = 0; a < texts.size(); ++a) {
      for (std::size_t b = a + 1U; b < texts.size(); ++b) {
        const ui::Rect& p = texts[a].second;
        const ui::Rect& q = texts[b].second;
        CAPTURE(texts[a].first, texts[b].first);
        CHECK_FALSE((p.x + 0.5F < q.x + q.w && q.x + 0.5F < p.x + p.w && p.y + 0.5F < q.y + q.h &&
                     q.y + 0.5F < p.y + p.h));
      }
    }
  }
}

TEST_CASE("Settings slider fill tracks bass reaction percentage", "[ui][layout][settings]") {
  UiState zero{.screen = UiScreen::Settings, .bass_reaction_percent = 0};
  UiState mid{.screen = UiScreen::Settings, .bass_reaction_percent = 100};
  UiState full{.screen = UiScreen::Settings, .bass_reaction_percent = 200};
  const LayoutResult l_zero = controls_on(ui::mobile_viewport(), zero);
  const LayoutResult l_mid = controls_on(ui::mobile_viewport(), mid);
  const LayoutResult l_full = controls_on(ui::mobile_viewport(), full);
  CHECK(widget(l_zero, "settings_bass_fill") == std::nullopt);
  const float track_w = widget(l_full, "settings_bass_track")->rect.w;
  CHECK(widget(l_mid, "settings_bass_fill")->rect.w == Catch::Approx(track_w * 0.5F));
  CHECK(widget(l_full, "settings_bass_fill")->rect.w == Catch::Approx(track_w));
}

// A library of 32 visuals: 9 calm, 16 flow, 7 wild, some liked.
std::vector<ui::VisualItem> pack_visuals() {
  std::vector<ui::VisualItem> visuals;
  for (std::size_t i = 0; i < 32; ++i) {
    visuals.push_back({.id = "v" + std::to_string(i),
                       .title = "Visual " + std::to_string(i),
                       .author = "Author",
                       .mood = i < 9    ? core::Mood::Calm
                               : i < 25 ? core::Mood::Flow
                                        : core::Mood::Wild,
                       .liked = i == 3 || i == 12 || i == 30,
                       .thumbnail = "thumb_" + std::to_string(i)});
  }
  return visuals;
}

UiState tv_library_state(std::string focused = {}) {
  UiState state{.screen = UiScreen::Library};
  state.visuals = pack_visuals();
  state.visual_id = "v5";
  state.title = "Visual 5";
  state.focused_id = std::move(focused);
  return state;
}

float to_dp(const Viewport& vp, float px) {
  return px / vp.density_scale;
}

TEST_CASE("the TV controls are one row of labeled buttons, first focus on Next",
          "[ui][tv][layout]") {
  const Viewport vp = ui::tv_viewport();
  UiState state{.screen = UiScreen::Controls,
                .visual_id = "a",
                .title = "Mashup (13)",
                .author = "Royal",
                .pool = core::PlaybackPool::Calm,
                .seconds_left = 14};
  const LayoutResult layout = ui::compute_layout(state, vp, InputMode::DPad);
  CHECK(ui::lint_layout(layout).passed());
  CHECK(layout.initial_focus_id == "next");
  CHECK(layout.focused_id == "next");

  const std::array<std::pair<std::string_view, std::string_view>, 7> expected{{
      {"favorite", "Like"},
      {"presets_drawer", "Library"},
      {"prev", "Previous"},
      {"play_pause_lock", "Stay"},
      {"next", "Next"},
      {"more", "More"},
      {"mood", "Mood"},
  }};
  float last_x = 0.0F;
  float row_y = -1.0F;
  for (const auto& [id, word] : expected) {
    const WidgetBox* button = nullptr;
    const WidgetBox* label = nullptr;
    for (const WidgetBox& w : layout.widgets) {
      if (w.id == id) {
        button = &w;
      } else if (w.id == std::string(id) + "_label") {
        label = &w;
      }
    }
    INFO("button=" << id);
    REQUIRE(button != nullptr);
    REQUIRE(label != nullptr);
    CHECK(label->label == word);
    CHECK(button->label.empty()); // The word is drawn by its own text.
    CHECK(button->focusable);
    CHECK(to_dp(vp, button->rect.h) == Catch::Approx(68.0F));
    CHECK(button->rect.x > last_x); // One row, in this order.
    last_x = button->rect.x;
    row_y = row_y < 0.0F ? button->rect.y : row_y;
    CHECK(button->rect.y == Catch::Approx(row_y));
    CHECK(button->accessible_label != "Back");
    CHECK(label->label != "Back");
  }
  // Name, ring, and the pool next to the countdown.
  const auto text = [&layout](std::string_view id) {
    for (const WidgetBox& w : layout.widgets) {
      if (w.id == id) {
        return w.label;
      }
    }
    return std::string();
  };
  CHECK(text("preset_title") == "Mashup (13)");
  CHECK(text("preset_author") == "Royal");
  CHECK(text("mood_name") == "Calm");
  CHECK(text("mood_detail") == "14 s");
  CHECK(find_widget_ptr(layout, "stay_ring") != nullptr);

  // The panel has radius 36 dp.
  const WidgetBox* dock = find_widget_ptr(layout, "transport_dock");
  REQUIRE(dock != nullptr);
  CHECK(to_dp(vp, dock->corner_radius) == Catch::Approx(36.0F));
}

TEST_CASE("the focused TV button is white with dark text and the others are not",
          "[ui][tv][layout]") {
  const Viewport vp = ui::tv_viewport();
  const ui::UiTheme theme = ui::default_dark_theme();
  for (const std::string_view focused :
       {"prev", "next", "play_pause_lock", "favorite", "hide", "presets_drawer", "mood", "more"}) {
    UiState state{.screen = UiScreen::Controls, .title = "T", .focused_id = std::string(focused)};
    const LayoutResult layout = ui::compute_layout(state, vp, InputMode::DPad);
    INFO("focused=" << focused);
    CHECK(ui::lint_layout(layout).passed());
    for (const WidgetBox& w : layout.widgets) {
      if (!w.focusable || w.id == "undo") {
        continue;
      }
      // Hiding has no word, so its icon is on the button itself.
      const WidgetBox* label = w.id == "hide" ? &w : find_widget_ptr(layout, w.id + "_label");
      REQUIRE(label != nullptr);
      const bool is_focused = w.id == focused;
      CHECK((w.bg_rgba.r == theme.ink.r && w.bg_rgba.a == 255U) == is_focused);
      CHECK(label->fg_rgba.r == (is_focused ? theme.ink_on_light.r : theme.ink.r));
    }
  }
}

namespace {

bool is_color(ColorRgba a, ColorRgba b) {
  return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
}

bool outlined_on(const WidgetBox& w) {
  return w.active && w.border_width > 0.0F &&
         is_color(w.border_rgba, ui::default_dark_theme().accent);
}

} // namespace

TEST_CASE("only the focus turns a button white", "[ui][theme][focus]") {
  const ui::UiTheme theme = ui::default_dark_theme();
  for (const Viewport& vp : ui::default_viewports()) {
    for (const SceneSpec& scene : ui::default_scenes()) {
      const LayoutResult layout = ui::evaluate_scene(scene, vp).layout;
      for (const WidgetBox& w : layout.widgets) {
        if (w.focusable && is_color(w.bg_rgba, theme.ink)) {
          INFO("viewport=" << vp.name << " scene=" << scene.id << " widget=" << w.id);
          CHECK(layout.focus_visible);
          CHECK(w.id == layout.focused_id);
        }
      }
    }
  }
}

TEST_CASE("a Settings button and the Undo over Settings take the white focus",
          "[ui][theme][focus]") {
  const ui::UiTheme theme = ui::default_dark_theme();
  for (const Viewport& vp : ui::default_viewports()) {
    for (const std::string_view focused : {"settings_listening", "undo"}) {
      INFO("viewport=" << vp.name << " focused=" << focused);
      const UiState state{.screen = UiScreen::Settings,
                          .message = ui::UiMessage::Restored,
                          .custom_message = "Restored 12 visuals",
                          .focused_id = std::string(focused)};
      const LayoutResult layout = ui::compute_layout(state, vp, InputMode::DPad);
      REQUIRE(layout.focused_id == focused);
      CHECK(is_color(widget(layout, focused)->bg_rgba, theme.ink));
      CHECK_FALSE(outlined_on(*widget(layout, focused)));
    }
  }
}

TEST_CASE("what is selected or on has the accent outline on every layout", "[ui][theme]") {
  for (const Viewport& vp : ui::default_viewports()) {
    INFO("viewport=" << vp.name);
    UiState controls{.screen = UiScreen::Controls, .title = "T", .liked = true, .locked = true};
    LayoutResult layout = controls_on(vp, controls);
    CHECK(outlined_on(*widget(layout, "play_pause_lock")));
    CHECK(outlined_on(*widget(layout, "favorite")));
    CHECK_FALSE(outlined_on(*widget(layout, "next")));

    controls.liked = false;
    controls.locked = false;
    layout = controls_on(vp, controls);
    CHECK_FALSE(outlined_on(*widget(layout, "play_pause_lock")));
    CHECK_FALSE(outlined_on(*widget(layout, "favorite")));

    layout = controls_on(vp, {.screen = UiScreen::Mood, .pool = core::PlaybackPool::Liked});
    CHECK(outlined_on(*widget(layout, "pool_liked")));
    CHECK_FALSE(outlined_on(*widget(layout, "pool_everything")));
    CHECK(outlined_on(*widget(layout, "pace_20")));

    layout = controls_on(vp, {.screen = UiScreen::SoundSource});
    CHECK(outlined_on(*widget(layout, "sound_device_0")));
    CHECK_FALSE(outlined_on(*widget(layout, "sound_demo_beat")));
    if (!vp.is_tv) {
      UiState library = library_state(numbered_visuals(4, "v"));
      library.library_filter = ui::LibraryFilter::All;
      layout = controls_on(vp, library);
      CHECK(outlined_on(*widget(layout, "library_chip_all")));
      CHECK_FALSE(outlined_on(*widget(layout, "library_chip_liked")));
    }
  }
}

TEST_CASE("a button that is focused and on shows both", "[ui][theme][focus]") {
  const ui::UiTheme theme = ui::default_dark_theme();
  for (const Viewport& vp : {ui::desktop_viewport(), ui::mobile_viewport(), ui::tv_viewport()}) {
    INFO("viewport=" << vp.name);
    const UiState state{.screen = UiScreen::Controls,
                        .title = "T",
                        .locked = true,
                        .focused_id = "play_pause_lock",
                        .focus_visible = true};
    const LayoutResult layout = controls_on(vp, state);
    const WidgetBox stay = *widget(layout, "play_pause_lock");
    CHECK(is_color(stay.bg_rgba, theme.ink));
    CHECK(is_color(stay.fg_rgba, theme.ink_on_light));
    CHECK(outlined_on(stay));
    CHECK(ui::lint_layout(layout).passed());
  }
}

TEST_CASE("the white fill recolors what is on the focused widget", "[ui][theme][focus]") {
  const ui::UiTheme theme = ui::default_dark_theme();
  const Viewport phone = ui::mobile_viewport();
  UiState state{.screen = UiScreen::Settings, .focus_visible = true};

  // A switch row that is off: the track stays visible on white, the knob stays white.
  state.focused_id = "settings_keep_clean";
  const LayoutResult plain = controls_on(phone, {.screen = UiScreen::Settings});
  LayoutResult layout = controls_on(phone, state);
  CHECK(is_color(widget(layout, "settings_keep_clean")->bg_rgba, theme.ink));
  CHECK(widget(layout, "settings_keep_clean")->rect.x <
        widget(plain, "settings_keep_clean")->rect.x);
  CHECK(is_color(widget(layout, "settings_keep_clean_title")->fg_rgba, theme.ink_on_light));
  CHECK(is_color(widget(layout, "settings_keep_clean_subtitle")->fg_rgba,
                 theme.ink_on_light_secondary));
  CHECK(is_color(widget(layout, "settings_keep_clean_track")->bg_rgba, theme.raised_on_light));
  CHECK(is_color(widget(layout, "settings_keep_clean_knob")->bg_rgba, theme.ink));
  CHECK(is_color(widget(layout, "settings_skip_flashing_title")->fg_rgba, theme.ink));
  CHECK(ui::lint_layout(layout).passed());

  // A switch that is on keeps its orange track.
  state.skip_flashing = true;
  state.focused_id = "settings_skip_flashing";
  layout = controls_on(phone, state);
  CHECK(is_color(widget(layout, "settings_skip_flashing_track")->bg_rgba, theme.accent));

  // A row's subtitle sits beside its button, on the dark panel.
  state.focused_id = "settings_mood";
  layout = controls_on(phone, state);
  CHECK(is_color(widget(layout, "settings_mood")->fg_rgba, theme.ink_on_light));
  CHECK(is_color(widget(layout, "settings_mood_subtitle")->fg_rgba, theme.ink_secondary));

  state.focused_id = "settings_bass_slider";
  layout = controls_on(phone, state);
  CHECK(is_color(widget(layout, "settings_bass_knob")->bg_rgba, theme.ink_on_light));
  CHECK(is_color(widget(layout, "settings_bass_track")->bg_rgba, theme.raised_on_light));

  const LayoutResult mood = controls_on(
      phone,
      {.screen = UiScreen::Controls, .title = "T", .focused_id = "mood", .focus_visible = true});
  CHECK(is_color(widget(mood, "mood_name")->fg_rgba, theme.ink_on_light));
  CHECK(is_color(widget(mood, "mood_chevron")->fg_rgba, theme.ink_on_light));
}

TEST_CASE("no icon stays white on the white fill", "[ui][theme][focus]") {
  const ui::UiTheme theme = ui::default_dark_theme();
  for (const Viewport& vp : ui::default_viewports()) {
    for (const SceneSpec& scene : ui::default_scenes()) {
      const InputMode mode = ui::default_input_mode(vp);
      for (const WidgetBox& button : ui::compute_layout(scene.state, vp, mode).widgets) {
        if (!button.focusable || !button.focus_fill) {
          continue;
        }
        UiState state = scene.state;
        state.focused_id = button.id;
        state.focus_visible = true;
        const LayoutResult layout = ui::compute_layout(state, vp, mode);
        const WidgetBox filled = *widget(layout, button.id);
        const auto inside = [](const ui::Rect& r, float x, float y) {
          return x >= r.x && x <= r.x + r.w && y >= r.y && y <= r.y + r.h;
        };
        for (const WidgetBox& w : layout.widgets) {
          const float x = w.rect.x + w.rect.w * 0.5F;
          const float y = w.rect.y + w.rect.h * 0.5F;
          // Scrolled-away widgets share the place but are not drawn there.
          if (w.icon.has_value() && inside(filled.rect, x, y) &&
              (!filled.clip_rect || inside(*filled.clip_rect, x, y)) &&
              (!w.clip_rect || inside(*w.clip_rect, x, y))) {
            INFO("viewport=" << vp.name << " scene=" << scene.id << " focused=" << button.id
                             << " icon=" << w.id);
            CHECK_FALSE(is_color(w.fg_rgba, theme.ink));
          }
        }
      }
    }
  }
}

TEST_CASE("the focused bass slider keeps its outline and clears the title", "[ui][focus]") {
  const Viewport phone = ui::mobile_viewport();
  const UiState state{
      .screen = UiScreen::Settings, .focused_id = "settings_bass_slider", .focus_visible = true};
  const LayoutResult layout = controls_on(phone, state);
  const WidgetBox slider = *widget(layout, "settings_bass_slider");
  REQUIRE(slider.focus_rect.has_value());
  CHECK(slider.rect.h / phone.density_scale >= 48.0F);
  const float reach = slider.focus_rect->h + 2.0F * layout.focus_outset_px;
  CHECK(reach <= slider.rect.h + 0.01F);
  const auto rects = commands_of<ui::DrawRectCmd>(layout.draw_list);
  CHECK(std::any_of(rects.begin(), rects.end(), [&](const ui::DrawRectCmd& cmd) {
    return is_color(cmd.fill_rgba, ui::default_dark_theme().ink) &&
           cmd.rect.h == Catch::Approx(slider.focus_rect->h);
  }));
}

TEST_CASE("a focused picture card keeps its picture and gets an outline", "[ui][tv][focus]") {
  const Viewport tv = ui::tv_viewport();
  const UiState state{
      .screen = UiScreen::Mood, .pool = core::PlaybackPool::Calm, .focused_id = "mood_calm"};
  const LayoutResult layout = ui::compute_layout(state, tv, InputMode::DPad);
  const WidgetBox calm = *widget(layout, "mood_calm");
  CHECK_FALSE(is_color(calm.bg_rgba, ui::default_dark_theme().ink));
  CHECK(outlined_on(calm));
  CHECK(layout.focus_outset_px == Catch::Approx(5.0F * tv.density_scale));
  CHECK(ui::lint_layout(layout).passed());
}

TEST_CASE("the TV controls move the focus along the row and wrap", "[ui][tv][dpad]") {
  const LayoutResult layout = ui::compute_layout(
      UiState{.screen = UiScreen::Controls, .title = "T"}, ui::tv_viewport(), InputMode::DPad);
  const std::array<std::string_view, 8> order{
      "hide", "favorite", "presets_drawer", "prev", "play_pause_lock", "next", "more", "mood"};
  for (std::size_t i = 0; i < order.size(); ++i) {
    const std::array<DPadKey, 1> right{DPadKey::Right};
    const std::array<DPadKey, 1> left{DPadKey::Left};
    CHECK(ui::apply_dpad_sequence(layout, std::string(order[i]), right) ==
          order[(i + 1U) % order.size()]);
    CHECK(ui::apply_dpad_sequence(layout, std::string(order[i]), left) ==
          order[(i + order.size() - 1U) % order.size()]);
  }
}

TEST_CASE("Undo takes the TV focus and stays inside the safe area", "[ui][tv][layout]") {
  const Viewport vp = ui::tv_viewport();
  for (const UiScreen screen : {UiScreen::Controls, UiScreen::None}) {
    UiState state{.screen = screen,
                  .title = "T",
                  .message = ui::UiMessage::Hidden,
                  .custom_message = "Hidden: T",
                  .focused_id = "undo"};
    const LayoutResult layout = ui::compute_layout(state, vp, InputMode::DPad);
    INFO("screen=" << static_cast<int>(screen));
    CHECK(layout.focused_id == "undo");
    CHECK(ui::lint_layout(layout).passed());
    const std::array<DPadKey, 1> down{DPadKey::Down};
    if (screen == UiScreen::Controls) {
      CHECK(ui::apply_dpad_sequence(layout, "undo", down) != "undo");
    }
  }
}

TEST_CASE("the TV library shows the focused thumbnail above rows of cards", "[ui][tv][library]") {
  const Viewport vp = ui::tv_viewport();
  UiState state = tv_library_state();
  state.visuals[5].thumbnail = "thumb_five";
  const LayoutResult layout = ui::compute_layout(state, vp, InputMode::DPad);
  CHECK(ui::lint_layout(layout).passed());
  CHECK(layout.visual_covered);

  // The picture fills the top 300 dp edge to edge and shows the thumbnail of the focused visual.
  const WidgetBox* preview = find_widget_ptr(layout, "tv_preview");
  REQUIRE(preview != nullptr);
  CHECK(preview->rect.x == 0.0F);
  CHECK(preview->rect.y == 0.0F);
  CHECK(preview->rect.w == static_cast<float>(vp.width));
  CHECK(to_dp(vp, preview->rect.h) == Catch::Approx(300.0F));
  CHECK(preview->image_key == "thumb_five");
  CHECK(layout.focused_id == ui::tv_card_id(ui::TvRow::Calm, 5)); // v5 is the sixth calm one.
  CHECK(find_widget_ptr(layout, "tv_preview_name")->label == "Visual 5");
  CHECK(find_widget_ptr(layout, "tv_preview_author")->label == "Author");

  // Focusing another card changes the picture without loading anything.
  state.focused_id = ui::tv_card_id(ui::TvRow::Flow, 2);
  const LayoutResult other = ui::compute_layout(state, vp, InputMode::DPad);
  CHECK(find_widget_ptr(other, "tv_preview")->image_key == "thumb_11");

  // Cards are 226 x 127 dp, 20 dp apart.
  const WidgetBox* first = find_widget_ptr(layout, ui::tv_card_id(ui::TvRow::Calm, 0));
  const WidgetBox* second = find_widget_ptr(layout, ui::tv_card_id(ui::TvRow::Calm, 1));
  REQUIRE(first != nullptr);
  REQUIRE(second != nullptr);
  CHECK(to_dp(vp, first->focus_rect->w) == Catch::Approx(226.0F));
  CHECK(to_dp(vp, first->focus_rect->h) == Catch::Approx(127.0F));
  CHECK(to_dp(vp, second->rect.x - first->rect.x - first->rect.w) == Catch::Approx(20.0F));
}

TEST_CASE("the TV library lists Liked (if any), Calm, Flow, and Wild", "[ui][tv][library]") {
  const Viewport vp = ui::tv_viewport();
  const auto titles = [](const LayoutResult& layout) {
    std::vector<std::string> found;
    for (const WidgetBox& w : layout.widgets) {
      if (w.id.rfind("tv_row_", 0) == 0) {
        found.push_back(w.label);
      }
    }
    return found;
  };
  // Scrolled to the top row, only that row and the next one are on screen.
  UiState state = tv_library_state(ui::tv_card_id(ui::TvRow::Liked, 0));
  CHECK(titles(ui::compute_layout(state, vp, InputMode::DPad)) ==
        std::vector<std::string>{"Liked", "Calm"});
  state.focused_id = ui::tv_card_id(ui::TvRow::Calm, 0);
  CHECK(titles(ui::compute_layout(state, vp, InputMode::DPad)) ==
        std::vector<std::string>{"Calm", "Flow"});
  state.focused_id = ui::tv_card_id(ui::TvRow::Wild, 0);
  CHECK(titles(ui::compute_layout(state, vp, InputMode::DPad)) == std::vector<std::string>{"Wild"});

  // No liked visual, no Liked row.
  for (ui::VisualItem& item : state.visuals) {
    item.liked = false;
  }
  state.focused_id = ui::tv_card_id(ui::TvRow::Calm, 0);
  const LayoutResult none_liked = ui::compute_layout(state, vp, InputMode::DPad);
  CHECK(titles(none_liked) == std::vector<std::string>{"Calm", "Flow"});
  CHECK(none_liked.library_scroll.tv_row_present ==
        std::array<bool, ui::kTvRowCount>{false, true, true, true});
  CHECK(ui::tv_card_ref(ui::tv_card_id(ui::TvRow::Flow, 7)) ==
        std::optional(ui::TvCardRef{ui::TvRow::Flow, 7}));
  CHECK_FALSE(ui::tv_card_ref("tv_card_9_1").has_value());
  CHECK_FALSE(ui::tv_card_ref("library_card_1").has_value());
}

TEST_CASE("every TV library card can have the focus inside the safe area, at most 12 pictures",
          "[ui][tv][library][lint]") {
  const Viewport vp = ui::tv_viewport();
  const UiState base = tv_library_state();
  const std::vector<ui::TvRowItems> rows = ui::tv_rows(base.visuals, ui::LibraryFilter::All);
  REQUIRE(rows.size() == 4U);
  std::size_t cards = 0;
  for (const ui::TvRowItems& row : rows) {
    for (std::size_t column = 0; column < row.items.size(); ++column) {
      UiState state = base;
      state.focused_id = ui::tv_card_id(row.row, column);
      const LayoutResult layout = ui::compute_layout(state, vp, InputMode::DPad);
      INFO("card=" << state.focused_id);
      const LintReport report = ui::lint_layout(layout);
      CHECK(report.passed());
      CHECK(layout.focused_id == state.focused_id);
      // The picture, and at most two rows of cards: no more than about 12 more pictures.
      std::size_t images = 0;
      for (const ui::DrawImageCmd& cmd : commands_of<ui::DrawImageCmd>(layout.draw_list)) {
        images +=
            cmd.rect.x < static_cast<float>(vp.width) && cmd.rect.x + cmd.rect.w > 0.0F ? 1U : 0U;
      }
      CHECK(images <= 13U);
      ++cards;
    }
  }
  CHECK(cards == 32U + 3U); // The three liked ones are in a second row.
}

TEST_CASE("the TV library's outline is 5 dp and the card grows by 1.06", "[ui][tv][library]") {
  const Viewport vp = ui::tv_viewport();
  UiState state = tv_library_state(ui::tv_card_id(ui::TvRow::Calm, 1));
  const LayoutResult focused = ui::compute_layout(state, vp, InputMode::DPad);
  state.focused_id = ui::tv_card_id(ui::TvRow::Calm, 0);
  const LayoutResult other = ui::compute_layout(state, vp, InputMode::DPad);
  const std::string id = ui::tv_card_id(ui::TvRow::Calm, 1);
  const WidgetBox* grown = find_widget_ptr(focused, id);
  const WidgetBox* normal = find_widget_ptr(other, id);
  REQUIRE(grown != nullptr);
  REQUIRE(normal != nullptr);
  CHECK(grown->rect.w == Catch::Approx(normal->rect.w * 1.06F));
  CHECK(grown->focus_rect->w == Catch::Approx(normal->focus_rect->w * 1.06F));
  // The name under it grows with it.
  CHECK(find_widget_ptr(focused, id + "_title")->text_density ==
        Catch::Approx(find_widget_ptr(other, id + "_title")->text_density * 1.06F));

  std::optional<ui::DrawRectCmd> ring;
  for (const ui::DrawRectCmd& cmd : commands_of<ui::DrawRectCmd>(focused.draw_list)) {
    if (cmd.is_focus_ring) {
      ring = cmd;
    }
  }
  REQUIRE(ring.has_value());
  CHECK(to_dp(vp, ring->border_width) == Catch::Approx(5.0F));
  CHECK(ring->border_rgba.r == 255U);
  CHECK(focused.focus_outset_px == Catch::Approx(5.0F * vp.density_scale));
}

TEST_CASE("TV rows scroll the focus into view and remember their column", "[ui][tv][library]") {
  const Viewport vp = ui::tv_viewport();
  UiState state = tv_library_state(ui::tv_card_id(ui::TvRow::Flow, 15));
  const LayoutResult far = ui::compute_layout(state, vp, InputMode::DPad);
  CHECK(far.library_scroll.tv_row_scroll[static_cast<std::size_t>(ui::TvRow::Flow)] > 0.0F);
  CHECK(far.library_scroll.tv_row_scroll[static_cast<std::size_t>(ui::TvRow::Calm)] == 0.0F);
  CHECK(ui::lint_layout(far).passed());

  // Up goes to the column the row above remembers, Down to the one below.
  state.tv_row_columns[static_cast<std::size_t>(ui::TvRow::Calm)] = 6;
  state.tv_row_columns[static_cast<std::size_t>(ui::TvRow::Wild)] = 2;
  const LayoutResult remembered = ui::compute_layout(state, vp, InputMode::DPad);
  const std::array<DPadKey, 1> up{DPadKey::Up};
  const std::array<DPadKey, 1> down{DPadKey::Down};
  CHECK(ui::apply_dpad_sequence(remembered, state.focused_id, up) ==
        ui::tv_card_id(ui::TvRow::Calm, 6));
  CHECK(ui::apply_dpad_sequence(remembered, state.focused_id, down) ==
        ui::tv_card_id(ui::TvRow::Wild, 2));
  // The row above scrolls to show that column.
  CHECK(remembered.library_scroll.tv_row_scroll[static_cast<std::size_t>(ui::TvRow::Calm)] > 0.0F);
}

TEST_CASE("a TV row scrolls sideways no further than the focused card needs", "[ui][tv][library]") {
  const Viewport vp = ui::tv_viewport();
  constexpr auto kFlow = static_cast<std::size_t>(ui::TvRow::Flow);
  const float step = 246.0F * vp.density_scale; // A card and the gap after it.
  UiState state = tv_library_state();
  const auto scroll_to = [&](std::size_t column) {
    state.focused_id = ui::tv_card_id(ui::TvRow::Flow, column);
    const LayoutResult layout = ui::compute_layout(state, vp, InputMode::DPad);
    state.tv_row_scroll = layout.library_scroll.tv_row_scroll;
    return state.tv_row_scroll[kFlow];
  };

  CHECK(scroll_to(0) == 0.0F);
  const float at_right = scroll_to(8);
  CHECK(at_right > 0.0F);
  CHECK(scroll_to(7) == Catch::Approx(at_right)); // Still in view.
  CHECK(scroll_to(9) == Catch::Approx(at_right + step));
  CHECK(scroll_to(2) == Catch::Approx(2.0F * step)); // Off to the left: it comes to the left edge.
  state.tv_row_scroll[kFlow] = std::numeric_limits<float>::quiet_NaN();
  CHECK(scroll_to(0) == 0.0F);
}

TEST_CASE("every TV library card is reachable with the D-pad from the first focus",
          "[ui][tv][library][dpad]") {
  const Viewport vp = ui::tv_viewport();
  UiState state = tv_library_state(ui::tv_card_id(ui::TvRow::Liked, 0));
  std::set<std::string> reached;
  std::string focus = ui::compute_layout(state, vp, InputMode::DPad).focused_id;
  CHECK(focus == ui::tv_card_id(ui::TvRow::Liked, 0));
  // Walk right along each row, then down, the way the controller does, keeping the scroll state.
  for (int guard = 0; guard < 200; ++guard) {
    reached.insert(focus);
    state.focused_id = focus;
    LayoutResult layout = ui::compute_layout(state, vp, InputMode::DPad);
    if (const auto ref = ui::tv_card_ref(focus)) {
      state.tv_row_columns[static_cast<std::size_t>(ref->row)] = ref->column;
    }
    for (std::size_t r = 0; r < ui::kTvRowCount; ++r) {
      if (layout.library_scroll.tv_row_present[r]) {
        state.tv_row_scroll[r] = layout.library_scroll.tv_row_scroll[r];
      }
    }
    layout = ui::compute_layout(state, vp, InputMode::DPad);
    const std::array<DPadKey, 1> right{DPadKey::Right};
    const std::array<DPadKey, 1> down{DPadKey::Down};
    std::string next = ui::apply_dpad_sequence(layout, focus, right);
    if (next == focus) {
      std::string first_of_next_row = ui::apply_dpad_sequence(layout, focus, down);
      if (first_of_next_row == focus) {
        break;
      }
      next = std::move(first_of_next_row);
    }
    focus = std::move(next);
  }
  CHECK(reached.size() > 20U);
  // Every card of every row, wherever the walk went.
  for (const ui::TvRowItems& row : ui::tv_rows(state.visuals, ui::LibraryFilter::All)) {
    CHECK(reached.contains(ui::tv_card_id(row.row, row.items.size() - 1U)));
  }
}

TEST_CASE("the TV overscan lint exempts the picture and scrolled cards, not the focus",
          "[ui][tv][lint]") {
  const Viewport vp = ui::tv_viewport();
  UiState state = tv_library_state(ui::tv_card_id(ui::TvRow::Calm, 0));
  LayoutResult layout = ui::compute_layout(state, vp, InputMode::DPad);
  REQUIRE(ui::lint_layout(layout).passed());
  // The picture runs to every edge, and some card is cut by the screen edge.
  CHECK(find_widget_ptr(layout, "tv_preview")->rect.x == 0.0F);
  bool cut = false;
  for (const WidgetBox& w : layout.widgets) {
    cut = cut || (w.overscan_exempt && w.rect.x + w.rect.w > static_cast<float>(vp.width));
  }
  CHECK(cut);

  // A label that is not a card may not.
  LayoutResult label = layout;
  for (WidgetBox& w : label.widgets) {
    if (w.id == "tv_preview_name") {
      w.rect.x = 40.0F;
    }
  }
  CHECK_FALSE(ui::lint_layout(label).tv_overscan_ok);

  // Nor may the focused card or its outline.
  LayoutResult moved = layout;
  for (WidgetBox& w : moved.widgets) {
    if (w.id == layout.focused_id) {
      w.focus_rect->x -= 20.0F;
    }
  }
  CHECK_FALSE(ui::lint_layout(moved).tv_overscan_ok);
  LayoutResult thick = layout;
  thick.focus_outset_px += 40.0F;
  CHECK_FALSE(ui::lint_layout(thick).tv_overscan_ok);
}

TEST_CASE("the TV library says so when there is nothing to show", "[ui][tv][library]") {
  UiState empty{.screen = UiScreen::Library};
  const LayoutResult layout = ui::compute_layout(empty, ui::tv_viewport(), InputMode::DPad);
  CHECK(ui::lint_layout(layout).passed());
  CHECK(find_widget_ptr(layout, "library_empty") != nullptr);
  CHECK(layout.initial_focus_id.empty());
}

TEST_CASE("the TV start hint draws the remote's keys inside the safe area", "[ui][tv][layout]") {
  const Viewport vp = ui::tv_viewport();
  const LayoutResult layout = ui::compute_layout(UiState{.start_hint = true}, vp, InputMode::DPad);
  CHECK(layout.overlay_visible);
  CHECK(ui::lint_layout(layout).passed());
  std::string words;
  for (const WidgetBox& w : layout.widgets) {
    words += w.label + "|";
  }
  for (const char* expected : {"Put some music on", "Previous", "Next", "Like", "Library", "OK"}) {
    CHECK(words.find(expected) != std::string::npos);
  }
  CHECK(layout.widgets.front().id == "start_hint");
  CHECK(UiState{.start_hint = true}.has_content());
  CHECK_FALSE(UiState{.start_hint = true}.overlay_visible());
  // Hidden again with the hint off.
  CHECK(ui::compute_layout(UiState{}, vp, InputMode::DPad).widgets.empty());
  // A controls panel replaces it.
  CHECK(
      find_widget_ptr(ui::compute_layout(UiState{.screen = UiScreen::Controls, .start_hint = true},
                                         vp, InputMode::DPad),
                      "start_hint") == nullptr);
}

TEST_CASE("every focusable widget carries its action or is explicitly special", "[ui][layout]") {
  auto app_info = std::make_shared<ui::AppInfo>();
  app_info->version = "1.0.0";
  app_info->licenses.push_back(
      {.title = ui::words::kLicense,
       .about = ui::words::kLicense,
       .text = std::make_shared<ui::LongText>("License text line one.\n\nLine two.")});

  std::vector<ui::VisualItem> visuals;
  visuals.push_back({.id = "v_calm", .title = "Calm One", .mood = core::Mood::Calm, .liked = true});
  visuals.push_back({.id = "v_flow", .title = "Flow One", .mood = core::Mood::Flow});
  visuals.push_back({.id = "v_wild", .title = "Wild One", .mood = core::Mood::Wild});
  visuals.push_back(
      {.id = "v_hidden", .title = "Hidden One", .mood = core::Mood::Flow, .hidden = true});

  auto base_state = [&](UiScreen screen) {
    UiState state;
    state.screen = screen;
    state.visual_id = "v_calm";
    state.title = "Calm One";
    state.author = "Author";
    state.can_hide = true;
    state.visuals = visuals;
    state.hidden_count = 1;
    state.liked_count = 1;
    state.exportable_count = 1;
    state.vsync = true;
    state.microphone_supported = true;
    state.import_supported = true;
    state.music_controls = true;
    state.music_playing = true;
    state.audio_output_devices = {{.id = "dev_1", .label = "Speakers"}};
    state.app_info = app_info;
    return state;
  };

  struct Case {
    std::string name;
    UiState state;
  };
  std::vector<Case> cases;
  cases.push_back({"none_undo", [&] {
                     UiState s = base_state(UiScreen::None);
                     s.message = ui::UiMessage::Hidden;
                     s.custom_message = "Hidden: Calm One";
                     return s;
                   }()});
  cases.push_back({"none_start_hint", [&] {
                     UiState s = base_state(UiScreen::None);
                     s.start_hint = true;
                     return s;
                   }()});
  cases.push_back({"controls", base_state(UiScreen::Controls)});
  cases.push_back({"library_all", base_state(UiScreen::Library)});
  cases.push_back({"library_hidden", [&] {
                     UiState s = base_state(UiScreen::Library);
                     s.library_filter = ui::LibraryFilter::Hidden;
                     s.message = ui::UiMessage::Restored;
                     s.custom_message = "Restored: Hidden One";
                     return s;
                   }()});
  cases.push_back({"mood", base_state(UiScreen::Mood)});
  cases.push_back({"settings", base_state(UiScreen::Settings)});
  cases.push_back({"settings_permission_missing", [&] {
                     UiState s = base_state(UiScreen::Settings);
                     s.audio_permission_missing = true;
                     s.vsync_refused = true;
                     return s;
                   }()});
  cases.push_back({"first_run", base_state(UiScreen::FirstRun)});
  cases.push_back({"no_sound_mic", base_state(UiScreen::NoSound)});
  cases.push_back({"no_sound_permission", [&] {
                     UiState s = base_state(UiScreen::NoSound);
                     s.audio_permission_missing = true;
                     return s;
                   }()});
  cases.push_back({"sound_source", base_state(UiScreen::SoundSource)});
  cases.push_back({"about", base_state(UiScreen::About)});
  cases.push_back({"license", base_state(UiScreen::License)});

  // Focusable widgets that do not dispatch a single UiAction on press.
  const std::set<std::string_view> special_without_action = {"settings_bass_slider"};

  const std::array<std::pair<Viewport, InputMode>, 4> targets{{
      {ui::desktop_viewport(), InputMode::Pointer},
      {ui::desktop_viewport(), InputMode::DPad},
      {ui::mobile_viewport(), InputMode::Touch},
      {ui::tv_viewport(), InputMode::DPad},
  }};

  std::size_t checked_actions = 0;
  std::size_t checked_special = 0;
  for (const auto& [vp, mode] : targets) {
    for (const Case& c : cases) {
      const LayoutResult layout = ui::compute_layout(c.state, vp, mode);
      INFO("viewport=" << vp.name << " mode=" << static_cast<int>(mode) << " case=" << c.name);
      for (const WidgetBox& w : layout.widgets) {
        INFO("widget=" << w.id);
        if (w.focusable) {
          if (special_without_action.contains(w.id)) {
            CHECK_FALSE(w.action.has_value());
            ++checked_special;
          } else {
            CHECK(w.action.has_value());
            ++checked_actions;
          }
        } else {
          CHECK_FALSE(w.action.has_value());
        }
      }
    }
  }
  CHECK(checked_actions > 0U);
  CHECK(checked_special > 0U);

  // Key action + argument bindings carried by widgets.
  const LayoutResult settings = ui::compute_layout(base_state(UiScreen::Settings),
                                                   ui::desktop_viewport(), InputMode::Pointer);
  const WidgetBox* listening = find_widget_ptr(settings, "settings_listening");
  REQUIRE(listening != nullptr);
  CHECK(listening->action == ui::UiAction::OpenScreen);
  CHECK(listening->action_args.screen == UiScreen::SoundSource);

  UiState missing_perm = base_state(UiScreen::Settings);
  missing_perm.audio_permission_missing = true;
  const LayoutResult permission_settings =
      ui::compute_layout(missing_perm, ui::mobile_viewport(), InputMode::Touch);
  const WidgetBox* allow = find_widget_ptr(permission_settings, "settings_listening");
  REQUIRE(allow != nullptr);
  CHECK(allow->action == ui::UiAction::AllowAudioAccess);

  const LayoutResult lib_all =
      ui::compute_layout(base_state(UiScreen::Library), ui::desktop_viewport(), InputMode::Pointer);
  const WidgetBox* card = find_widget_ptr(lib_all, ui::library_card_id(0));
  REQUIRE(card != nullptr);
  CHECK(card->action == ui::UiAction::SelectPreset);
  CHECK(card->action_args.visual_id == "v_calm");

  UiState lib_hidden_state = base_state(UiScreen::Library);
  lib_hidden_state.library_filter = ui::LibraryFilter::Hidden;
  const LayoutResult lib_hidden =
      ui::compute_layout(lib_hidden_state, ui::desktop_viewport(), InputMode::Pointer);
  const WidgetBox* hidden_card = find_widget_ptr(lib_hidden, ui::library_card_id(0));
  REQUIRE(hidden_card != nullptr);
  CHECK(hidden_card->action == ui::UiAction::RestoreVisual);
  CHECK(hidden_card->action_args.visual_id == "v_hidden");

  const LayoutResult tv_lib =
      ui::compute_layout(base_state(UiScreen::Library), ui::tv_viewport(), InputMode::DPad);
  const WidgetBox* tv_card = find_widget_ptr(tv_lib, ui::tv_card_id(ui::TvRow::Liked, 0));
  REQUIRE(tv_card != nullptr);
  CHECK(tv_card->action == ui::UiAction::SelectPreset);
  CHECK(tv_card->action_args.visual_id == "v_calm");

  const LayoutResult sound = ui::compute_layout(base_state(UiScreen::SoundSource),
                                                ui::desktop_viewport(), InputMode::Pointer);
  const WidgetBox* dev1 = find_widget_ptr(sound, "sound_device_1");
  REQUIRE(dev1 != nullptr);
  CHECK(dev1->action == ui::UiAction::SelectAudioSource);
  CHECK(dev1->action_args.output_device == "dev_1");

  const LayoutResult about =
      ui::compute_layout(base_state(UiScreen::About), ui::desktop_viewport(), InputMode::Pointer);
  const WidgetBox* lic = find_widget_ptr(about, ui::license_row_id(0));
  REQUIRE(lic != nullptr);
  CHECK(lic->action == ui::UiAction::OpenScreen);
  CHECK(lic->action_args.screen == UiScreen::License);
  CHECK(lic->action_args.license == 0U);
}

} // namespace
} // namespace spectrae
