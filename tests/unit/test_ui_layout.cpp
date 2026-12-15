#include "ui/layout.hpp"
#include "ui/layout_lint.hpp"
#include "ui/scene_registry.hpp"
#include "ui/software_raster.hpp"
#include "ui/ui_state.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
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
using ui::UiState;
using ui::Viewport;
using ui::WidgetBox;

LayoutResult make_valid_layout(Viewport vp, InputMode mode) {
  UiState state{
      .overlay_visible = true,
      .preset_name = "Test Preset",
      .preset_tier = "TV-SAFE",
      .is_favorite = false,
      .is_locked = false,
      .audio_source_label = "AUDIO: TEST",
      .audio_status_banner = "",
      .fps = 60.0F,
      .internal_scale = 1.0F,
      .preset_drawer_open = false,
      .drawer_presets = {"Preset A", "Preset B"},
      .focused_id = "prev",
  };
  return ui::compute_layout(state, vp, mode);
}

bool has_rule(const LintReport& report, LintRule rule) {
  return std::any_of(report.violations.begin(), report.violations.end(),
                     [rule](const ui::LintViolation& v) { return v.rule == rule; });
}

TEST_CASE("All registered gallery scenes pass every lint across desktop, mobile, and TV",
          "[ui][gallery][lint]") {
  const std::vector<SceneSpec> scenes = ui::default_scenes();
  const std::array<Viewport, 3> viewports = ui::default_viewports();
  REQUIRE(scenes.size() == 5);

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
      CHECK_FALSE(eval.layout.widgets.empty());
      CHECK_FALSE(eval.layout.draw_list.rects.empty());
      CHECK_FALSE(eval.layout.draw_list.texts.empty());
    }
  }
}

TEST_CASE("Hidden overlay produces empty widget and draw lists", "[ui][layout]") {
  UiState state;
  state.overlay_visible = false;
  const LayoutResult layout = ui::compute_layout(state, ui::desktop_viewport(), InputMode::Pointer);
  CHECK(layout.widgets.empty());
  CHECK(layout.focus_links.empty());
  CHECK(layout.draw_list.rects.empty());
  CHECK(layout.draw_list.texts.empty());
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

  // 5% of 1920 = 96px. Place brand_title at x = 95px.
  for (WidgetBox& w : layout.widgets) {
    if (w.id == "brand_title") {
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
  bad_focus.focused_id = "brand_title"; // Non-focusable label.
  const LintReport bad_focus_report = ui::lint_layout(bad_focus);
  CHECK_FALSE(bad_focus_report.focus_reachability_ok);
  CHECK(has_rule(bad_focus_report, LintRule::FocusReachability));
}

TEST_CASE("Lint detects touch targets smaller than 48dp on Touch mode", "[ui][lint]") {
  LayoutResult layout = make_valid_layout(ui::mobile_viewport(), InputMode::Touch);
  REQUIRE(ui::lint_layout(layout).passed());

  // At density_scale 3.0, 48dp = 144px; 143px = 47.67dp must fail.
  for (WidgetBox& w : layout.widgets) {
    if (w.id == "ban") {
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
    if (w.id == "tier_badge") {
      w.fg_rgba = grey_pass;
      w.bg_rgba = white;
    }
  }
  CHECK(ui::lint_layout(pass_layout).contrast_ratio_ok);

  LayoutResult fail_layout = make_valid_layout(ui::desktop_viewport(), InputMode::Pointer);
  for (WidgetBox& w : fail_layout.widgets) {
    if (w.id == "tier_badge") {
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
    if (w.id == "tier_badge") {
      w.fg_rgba = {110, 118, 129, 255};
      w.bg_rgba = {48, 54, 61, 255};
    }
  }
  const LintReport report = ui::lint_layout(layout);
  CHECK_FALSE(report.contrast_ratio_ok);
  CHECK(has_rule(report, LintRule::ContrastRatio));
}

TEST_CASE("Portrait mobile DPad layout connects 3x2 controls and drawer items",
          "[ui][dpad][lint]") {
  const LayoutResult closed = make_valid_layout(ui::mobile_viewport(), InputMode::DPad);
  const LintReport closed_report = ui::lint_layout(closed);
  CHECK(closed_report.focus_reachability_ok);
  CHECK(closed_report.passed());

  const std::array<DPadKey, 3> grid_seq{DPadKey::Down, DPadKey::Right, DPadKey::Up};
  CHECK(ui::apply_dpad_sequence(closed, "prev", grid_seq) == "play_pause_lock");

  UiState drawer_state{
      .overlay_visible = true,
      .preset_name = "Preset A",
      .preset_tier = "TV-SAFE",
      .is_favorite = false,
      .is_locked = false,
      .audio_source_label = "AUDIO: TEST",
      .audio_status_banner = "",
      .fps = 60.0F,
      .internal_scale = 1.0F,
      .preset_drawer_open = true,
      .drawer_presets = {"Preset A", "Preset B"},
      .focused_id = "prev",
  };
  const LayoutResult open =
      ui::compute_layout(drawer_state, ui::mobile_viewport(), InputMode::DPad);
  const LintReport open_report = ui::lint_layout(open);
  CHECK(open_report.focus_reachability_ok);
  CHECK(open_report.passed());

  const std::array<DPadKey, 1> up_key{DPadKey::Up};
  CHECK(ui::apply_dpad_sequence(open, "prev", up_key).rfind("drawer_item_", 0) == 0);
  const std::array<DPadKey, 2> up_back{DPadKey::Up, DPadKey::Back};
  CHECK(ui::apply_dpad_sequence(open, "prev", up_back) == "presets_drawer");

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

TEST_CASE("Scripted D-pad sequence moves focus across controls and drawer items", "[ui][dpad]") {
  const std::vector<SceneSpec> scenes = ui::default_scenes();
  const auto it = std::find_if(scenes.begin(), scenes.end(),
                               [](const SceneSpec& s) { return s.id == "tv_dpad_focused"; });
  REQUIRE(it != scenes.end());

  const SceneEvaluation eval = ui::evaluate_scene(*it, ui::tv_viewport());
  CHECK(eval.layout.focused_id == "next");
  REQUIRE(eval.focus_chain.size() == 4);
  CHECK(eval.focus_chain[0] == "prev");
  CHECK(eval.focus_chain[1] == "play_pause_lock");
  CHECK(eval.focus_chain[2] == "next");
  CHECK(eval.focus_chain[3] == "next");

  // Wrapping left from prev lands on presets_drawer.
  const std::array<DPadKey, 1> left_key{DPadKey::Left};
  CHECK(ui::apply_dpad_sequence(eval.layout, "prev", left_key) == "presets_drawer");

  // With preset drawer open, Up reaches drawer items and Back returns to presets_drawer.
  const auto drawer_it = std::find_if(scenes.begin(), scenes.end(), [](const SceneSpec& s) {
    return s.id == "preset_drawer_open";
  });
  REQUIRE(drawer_it != scenes.end());
  const LayoutResult drawer_layout =
      ui::compute_layout(drawer_it->state, ui::tv_viewport(), InputMode::DPad);
  const std::array<DPadKey, 2> up_then_back{DPadKey::Up, DPadKey::Back};
  CHECK(ui::apply_dpad_sequence(drawer_layout, "presets_drawer", up_then_back) == "presets_drawer");
  const std::array<DPadKey, 1> just_up{DPadKey::Up};
  CHECK(
      ui::apply_dpad_sequence(drawer_layout, "presets_drawer", just_up).rfind("drawer_item_", 0) ==
      0);
}

TEST_CASE("Software rasterizer renders deterministic non-flat frames", "[ui][raster]") {
  const std::vector<SceneSpec> scenes = ui::default_scenes();
  const SceneEvaluation eval = ui::evaluate_scene(scenes.front(), ui::desktop_viewport());

  const ui::RgbaImage frame_a = ui::render_gallery_frame(eval.layout);
  const ui::RgbaImage frame_b = ui::render_gallery_frame(eval.layout);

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

} // namespace
} // namespace spectrae
