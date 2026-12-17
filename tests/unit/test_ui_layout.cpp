#include "ui/layout.hpp"
#include "ui/layout_lint.hpp"
#include "ui/scene_registry.hpp"
#include "ui/software_raster.hpp"
#include "ui/ui_state.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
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
  REQUIRE(scenes.size() == 8);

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
      if (!scene.state.overlay_visible) {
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
  state.overlay_visible = false;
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

TEST_CASE("fullscreen_pure draws no HUD on desktop, mobile, and TV", "[ui][gallery][overlay]") {
  CHECK_FALSE(UiState{}.overlay_visible);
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

TEST_CASE("OverlayAutoHide reveals on activity and hides after the timeout", "[ui][overlay]") {
  ui::OverlayAutoHide overlay;
  CHECK(overlay.timeout_seconds() == 3.0);
  CHECK_FALSE(overlay.is_visible());

  overlay.on_user_activity();
  CHECK(overlay.is_visible());
  overlay.tick(2.0);
  overlay.tick(0.5);
  CHECK(overlay.is_visible());
  overlay.on_user_activity(); // Restarts the timeout.
  overlay.tick(2.5);
  CHECK(overlay.is_visible());
  overlay.tick(0.5);
  CHECK_FALSE(overlay.is_visible());
  overlay.tick(1.0);
  CHECK_FALSE(overlay.is_visible());

  overlay.toggle();
  CHECK(overlay.is_visible());
  overlay.toggle();
  CHECK_FALSE(overlay.is_visible());
}

TEST_CASE("OverlayAutoHide stays up while the preset drawer is open", "[ui][overlay]") {
  ui::OverlayAutoHide overlay;
  overlay.tick(1.0, true);
  CHECK_FALSE(overlay.is_visible()); // An open drawer never reveals a hidden overlay.

  overlay.on_user_activity();
  overlay.tick(60.0, true);
  CHECK(overlay.is_visible());
  overlay.tick(2.0); // The timeout restarts when the drawer closes.
  CHECK(overlay.is_visible());
  overlay.tick(1.0);
  CHECK_FALSE(overlay.is_visible());

  overlay.on_user_activity();
  overlay.hide_now();
  overlay.tick(1.0, true);
  CHECK_FALSE(overlay.is_visible());
}

TEST_CASE("OverlayAutoHide ignores negative and NaN time", "[ui][overlay]") {
  constexpr double kNan = std::numeric_limits<double>::quiet_NaN();
  ui::OverlayAutoHide overlay(1.0);
  overlay.on_user_activity();
  overlay.tick(0.5);
  overlay.tick(-10.0);
  overlay.tick(kNan);
  CHECK(overlay.is_visible());
  overlay.tick(0.5);
  CHECK_FALSE(overlay.is_visible());

  CHECK(ui::OverlayAutoHide(kNan).timeout_seconds() == 3.0);
  CHECK(ui::OverlayAutoHide(-1.0).timeout_seconds() == 3.0);
}

TEST_CASE("A custom UiTheme restyles layout and software rendering", "[ui][theme][raster]") {
  const Viewport vp = ui::desktop_viewport();
  const UiState state = ui::default_scenes().front().state;

  ui::UiTheme theme = ui::default_dark_theme();
  theme.pane = {255, 0, 255, 255};
  theme.ink = {0, 255, 0, 255};
  theme.radius_bar = 0.0F;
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
    CHECK(custom.widgets[i].corner_radius == 0.0F);
  }
  REQUIRE(custom.widgets.front().id == "brand_title");
  CHECK(custom.widgets.front().bg_rgba.g == 0);
  const std::vector<ui::DrawRectCmd> rects = commands_of<ui::DrawRectCmd>(custom.draw_list);
  CHECK(std::any_of(rects.begin(), rects.end(), [](const ui::DrawRectCmd& r) {
    return r.is_focus_ring && r.border_width == 4.0F && r.border_rgba.g == 255 &&
           r.border_rgba.r == 0;
  }));

  ui::RgbaImage dark_frame = ui::make_test_pattern(vp.width, vp.height);
  ui::RgbaImage custom_frame = dark_frame;
  ui::SoftwareOverlayRenderer dark_renderer(dark_frame);
  ui::SoftwareOverlayRenderer custom_renderer(custom_frame, theme);
  ui::IUiOverlayRenderer& renderer = custom_renderer;
  dark_renderer.render_overlay(state, vp, InputMode::DPad);
  renderer.render_overlay(state, vp, InputMode::DPad);
  CHECK(dark_frame.rgba == ui::render_gallery_frame(dark).rgba);
  CHECK(custom_frame.rgba == ui::render_gallery_frame(custom).rgba);
  CHECK(custom_frame.rgba != dark_frame.rgba);

  // A hidden overlay leaves the visualizer frame untouched.
  const ui::RgbaImage before = custom_frame;
  renderer.render_overlay(UiState{}, vp, InputMode::DPad);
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

TEST_CASE("OverlayAutoHide pinning keeps overlay visible until unpinned or explicitly hidden",
          "[ui][overlay]") {
  ui::OverlayAutoHide overlay(3.0);
  CHECK_FALSE(overlay.is_pinned());
  CHECK_FALSE(overlay.is_visible());

  // Pinning reveals the overlay and keeps it visible indefinitely across ticks.
  overlay.set_pinned(true);
  CHECK(overlay.is_pinned());
  CHECK(overlay.is_visible());
  overlay.tick(100.0);
  overlay.tick(500.0);
  CHECK(overlay.is_pinned());
  CHECK(overlay.is_visible());

  // User activity while pinned preserves pinned state.
  overlay.on_user_activity();
  CHECK(overlay.is_pinned());
  CHECK(overlay.is_visible());

  // Unpinning restarts the inactivity timer from zero so the overlay gets a full timeout.
  overlay.set_pinned(false);
  CHECK_FALSE(overlay.is_pinned());
  CHECK(overlay.is_visible());
  overlay.tick(2.5);
  CHECK(overlay.is_visible());
  overlay.tick(0.5);
  CHECK_FALSE(overlay.is_visible());

  // toggle_pinned toggles on/off cleanly.
  overlay.toggle_pinned();
  CHECK(overlay.is_pinned());
  CHECK(overlay.is_visible());
  overlay.tick(10.0);
  CHECK(overlay.is_visible());

  // Explicit hide_now() unpins and hides cleanly.
  overlay.hide_now();
  CHECK_FALSE(overlay.is_pinned());
  CHECK_FALSE(overlay.is_visible());

  // Explicit toggle() while pinned unpins and hides cleanly.
  overlay.toggle_pinned();
  REQUIRE(overlay.is_pinned());
  overlay.toggle();
  CHECK_FALSE(overlay.is_pinned());
  CHECK_FALSE(overlay.is_visible());
}

TEST_CASE("Pin overlay button renders distinct active state and passes lints on all viewports",
          "[ui][layout][lint][raster]") {
  for (const bool pinned : {false, true}) {
    for (const Viewport& vp : ui::default_viewports()) {
      UiState state{
          .overlay_visible = true,
          .overlay_pinned = pinned,
          .preset_name = "Geiss - Cosmic Plasma",
          .preset_tier = "TV-SAFE",
          .audio_source_label = "AUDIO: VISUALIZER(0)",
          .engine_label = "MILKDROP",
          .fps = 60.0F,
          .internal_scale = 1.0F,
          .preset_drawer_open = false,
          .drawer_presets = {"Preset A", "Preset B"},
          .focused_id = "pin_overlay",
      };
      const LayoutResult layout = ui::compute_layout(state, vp, ui::default_input_mode(vp));
      const LintReport report = ui::lint_layout(layout);
      INFO("viewport=" << vp.name << " pinned=" << pinned);
      CHECK(report.passed());
      const auto it = std::find_if(layout.widgets.begin(), layout.widgets.end(),
                                   [](const WidgetBox& w) { return w.id == "pin_overlay"; });
      REQUIRE(it != layout.widgets.end());
      CHECK(it->label == (pinned ? "PINNED" : "PIN"));
      CHECK(it->active == pinned);
    }
  }

  const Viewport vp = ui::desktop_viewport();
  UiState unpinned = ui::default_scenes().front().state;
  unpinned.overlay_pinned = false;
  UiState pinned = unpinned;
  pinned.overlay_pinned = true;

  ui::RgbaImage img_unpinned = ui::make_solid_image(vp.width, vp.height, {0, 0, 0, 0});
  ui::RgbaImage img_pinned = ui::make_solid_image(vp.width, vp.height, {0, 0, 0, 0});
  ui::SoftwareOverlayRenderer(img_unpinned).render_overlay(unpinned, vp, InputMode::Pointer);
  ui::SoftwareOverlayRenderer(img_pinned).render_overlay(pinned, vp, InputMode::Pointer);
  CHECK(img_pinned.rgba != img_unpinned.rgba);
}

TEST_CASE("Scrollable preset drawer exposes all 32+ items, scrollbar, and clips cleanly",
          "[ui][layout][raster][lint]") {
  std::vector<std::string> presets;
  presets.reserve(36);
  for (int i = 0; i < 36; ++i) {
    presets.push_back("Preset Row " + std::to_string(i));
  }

  for (const Viewport& vp : ui::default_viewports()) {
    UiState state{
        .overlay_visible = true,
        .preset_name = presets.front(),
        .preset_tier = "TV-SAFE",
        .audio_source_label = "AUDIO: VISUALIZER(0)",
        .engine_label = "MILKDROP",
        .fps = 60.0F,
        .internal_scale = 1.0F,
        .preset_drawer_open = true,
        .drawer_scroll_offset = 0.0F,
        .drawer_presets = presets,
        .focused_id = "prev",
    };

    const InputMode mode = ui::default_input_mode(vp);
    const LayoutResult top = ui::compute_layout(state, vp, mode);
    INFO("viewport=" << vp.name);
    CHECK(ui::lint_layout(top).passed());
    REQUIRE(top.drawer_scroll.open);
    REQUIRE(top.drawer_scroll.max_scroll > 0.0F);
    CHECK(top.drawer_scroll.scroll_offset == 0.0F);

    const auto find_widget = [](const LayoutResult& l, std::string_view id) -> const WidgetBox* {
      for (const WidgetBox& w : l.widgets) {
        if (w.id == id) {
          return &w;
        }
      }
      return nullptr;
    };
    const WidgetBox* track_top = find_widget(top, "drawer_scrollbar_track");
    const WidgetBox* thumb_top = find_widget(top, "drawer_scrollbar_thumb");
    REQUIRE(track_top != nullptr);
    REQUIRE(thumb_top != nullptr);
    CHECK(thumb_top->rect.y == Catch::Approx(track_top->rect.y));
    CHECK(find_widget(top, "drawer_item_0") != nullptr);
    CHECK(find_widget(top, "drawer_item_35") == nullptr);

    // Scroll all the way past the bottom: clamps to max_scroll and reaches the 36th preset.
    state.drawer_scroll_offset = top.drawer_scroll.max_scroll + 5000.0F;
    const LayoutResult bottom = ui::compute_layout(state, vp, mode);
    CHECK(ui::lint_layout(bottom).passed());
    CHECK(bottom.drawer_scroll.scroll_offset == Catch::Approx(top.drawer_scroll.max_scroll));
    const WidgetBox* last_row = find_widget(bottom, "drawer_item_35");
    REQUIRE(last_row != nullptr);
    CHECK(last_row->label == "Preset Row 35");
    CHECK(find_widget(bottom, "drawer_item_0") == nullptr);

    const WidgetBox* track_bot = find_widget(bottom, "drawer_scrollbar_track");
    const WidgetBox* thumb_bot = find_widget(bottom, "drawer_scrollbar_thumb");
    REQUIRE(track_bot != nullptr);
    REQUIRE(thumb_bot != nullptr);
    CHECK(thumb_bot->rect.y + thumb_bot->rect.h ==
          Catch::Approx(track_bot->rect.y + track_bot->rect.h));
    CHECK(thumb_bot->rect.y > thumb_top->rect.y);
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

TEST_CASE("Short viewport clips drawer cleanly without overlapping the dock", "[ui][layout]") {
  std::vector<std::string> presets;
  presets.reserve(32);
  for (int i = 0; i < 32; ++i) {
    presets.push_back("Preset " + std::to_string(i));
  }

  UiState state;
  state.overlay_visible = true;
  state.preset_name = presets.front();
  state.preset_tier = "TV-SAFE";
  state.audio_source_label = "AUDIO: TEST";
  state.fps = 60.0F;
  state.internal_scale = 1.0F;
  state.preset_drawer_open = true;
  state.drawer_scroll_offset = 0.0F;
  state.drawer_presets = presets;
  state.focused_id = "prev";

  for (const Viewport vp :
       {Viewport{"short", 640, 300, 1.0F, false}, Viewport{"ultra_short", 640, 220, 1.0F, false}}) {
    INFO("viewport=" << vp.name);
    const LayoutResult layout = ui::compute_layout(state, vp, InputMode::Pointer);
    const auto find_widget = [&](std::string_view id) -> const WidgetBox* {
      for (const WidgetBox& w : layout.widgets) {
        if (w.id == id) {
          return &w;
        }
      }
      return nullptr;
    };
    const WidgetBox* dock = find_widget("transport_dock");
    const WidgetBox* hide_btn = find_widget("presets_drawer");
    REQUIRE(dock != nullptr);
    REQUIRE(hide_btn != nullptr);

    CHECK(layout.drawer_scroll.open);
    CHECK(layout.drawer_scroll.list_rect.h == 0.0F);
    CHECK(layout.drawer_scroll.max_scroll == 0.0F);
    CHECK(layout.drawer_scroll.drawer_rect.y + layout.drawer_scroll.drawer_rect.h <= dock->rect.y);

    for (const WidgetBox& w : layout.widgets) {
      CHECK(w.id.rfind("drawer_item_", 0) != 0);
      CHECK(w.id != "drawer_scrollbar_track");
      CHECK(w.id != "drawer_scrollbar_thumb");
      if (w.id == "preset_drawer" || w.id == "drawer_header") {
        CHECK(w.rect.y + w.rect.h <= dock->rect.y);
        CHECK(w.rect.y + w.rect.h <=
              layout.drawer_scroll.drawer_rect.y + layout.drawer_scroll.drawer_rect.h + 0.01F);
        CHECK(w.rect.y >= layout.drawer_scroll.drawer_rect.y - 0.01F);
      }
    }
  }
}

TEST_CASE("Drawer focus ring expands vertically without clipping first or last visible row",
          "[ui][layout][dpad]") {
  std::vector<std::string> presets;
  presets.reserve(20);
  for (int i = 0; i < 20; ++i) {
    presets.push_back("Preset " + std::to_string(i));
  }

  const Viewport vp = ui::tv_viewport();
  UiState state;
  state.overlay_visible = true;
  state.preset_name = presets.front();
  state.preset_tier = "TV-SAFE";
  state.audio_source_label = "AUDIO: TEST";
  state.engine_label = "MILKDROP";
  state.fps = 60.0F;
  state.internal_scale = 1.0F;
  state.preset_drawer_open = true;
  state.drawer_scroll_offset = 0.0F;
  state.drawer_presets = presets;
  state.focused_id = "drawer_item_0";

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
  // Top of focus ring on first visible row is inside ring_clip and clamped to drawer_rect.
  CHECK(first_ring->clip_rect->y <= first_ring->rect.y + 0.01F);
  CHECK(first_ring->clip_rect->y >= top_layout.drawer_scroll.drawer_rect.y - 0.01F);
  CHECK(first_ring->clip_rect->y + first_ring->clip_rect->h <=
        top_layout.drawer_scroll.drawer_rect.y + top_layout.drawer_scroll.drawer_rect.h + 0.01F);

  // Scroll to bottom and focus the last visible row.
  state.drawer_scroll_offset = top_layout.drawer_scroll.max_scroll;
  state.focused_id = "drawer_item_19";
  const LayoutResult bot_layout = ui::compute_layout(state, vp, InputMode::DPad);
  const std::optional<ui::DrawRectCmd> last_ring = find_focus_ring(bot_layout);
  REQUIRE(last_ring.has_value());
  REQUIRE(last_ring->clip_rect.has_value());
  CHECK(last_ring->clip_rect->y + last_ring->clip_rect->h >=
        last_ring->rect.y + last_ring->rect.h - 0.01F);
  CHECK(last_ring->clip_rect->y + last_ring->clip_rect->h <=
        bot_layout.drawer_scroll.drawer_rect.y + bot_layout.drawer_scroll.drawer_rect.h + 0.01F);
}

TEST_CASE("Pin overlay D-pad Right does not wrap left to engine toggle", "[ui][dpad]") {
  UiState state;
  state.overlay_visible = true;
  state.preset_name = "Preset A";
  state.preset_tier = "TV-SAFE";
  state.audio_source_label = "AUDIO: TEST";
  state.engine_label = "MILKDROP";
  state.fps = 60.0F;
  state.internal_scale = 1.0F;
  state.preset_drawer_open = false;
  state.drawer_presets = {"Preset A", "Preset B"};
  state.focused_id = "pin_overlay";
  const LayoutResult layout = ui::compute_layout(state, ui::tv_viewport(), InputMode::DPad);
  CHECK(ui::lint_layout(layout).passed());

  const std::array<DPadKey, 1> right_key{DPadKey::Right};
  const std::array<DPadKey, 1> left_key{DPadKey::Left};
  CHECK(ui::apply_dpad_sequence(layout, "pin_overlay", right_key) == "pin_overlay");
  CHECK(ui::apply_dpad_sequence(layout, "pin_overlay", left_key) == "engine_toggle");
  CHECK(ui::apply_dpad_sequence(layout, "engine_toggle", right_key) == "pin_overlay");
}

TEST_CASE("Engine toggle button passes all layout lints across desktop, mobile, and TV",
          "[ui][layout][lint]") {
  for (const bool drawer_open : {false, true}) {
    for (const std::string& engine_label : {std::string("MILKDROP"), std::string("NATIVE")}) {
      for (const Viewport& vp : ui::default_viewports()) {
        UiState state{
            .overlay_visible = true,
            .preset_name = "Geiss - Cosmic Plasma",
            .preset_tier = "TV-SAFE",
            .audio_source_label = "AUDIO: VISUALIZER(0)",
            .audio_status_banner = "FALLBACK: Visualizer API active",
            .engine_label = engine_label,
            .fps = 60.0F,
            .internal_scale = 1.0F,
            .preset_drawer_open = drawer_open,
            .drawer_presets = {"Preset A", "Preset B"},
            .focused_id = "prev",
        };
        const LayoutResult layout = ui::compute_layout(state, vp, ui::default_input_mode(vp));
        const LintReport report = ui::lint_layout(layout);
        INFO("viewport=" << vp.name << " engine=" << engine_label << " drawer=" << drawer_open);
        CHECK(report.passed());
        const bool has_btn =
            std::any_of(layout.widgets.begin(), layout.widgets.end(),
                        [](const WidgetBox& w) { return w.id == "engine_toggle" && w.visible; });
        CHECK(has_btn);
      }
    }
  }
}

TEST_CASE("Names too long for their box are cut with an ellipsis on every screen",
          "[ui][layout][lint]") {
  const std::string name = "\xC5\x81ukasz & Rovastar - Hyperkaleidoscope (Glow Mix) [Extended "
                           "Remix for Very Wide Screens, Second Edition]";
  std::vector<Viewport> viewports{{"phone_landscape", 2400, 1080, 3.0F, false},
                                  {"foldable", 1968, 2184, 2.625F, false}};
  for (const Viewport& vp : ui::default_viewports()) {
    viewports.push_back(vp);
  }
  for (const Viewport& vp : viewports) {
    UiState state;
    state.overlay_visible = true;
    state.preset_name = name;
    state.audio_source_label = "AUDIO: " + name;
    state.audio_status_banner = "FALLBACK: " + name;
    state.preset_drawer_open = true;
    state.drawer_presets = {name};
    const LayoutResult layout = ui::compute_layout(state, vp, ui::default_input_mode(vp));
    INFO("viewport=" << vp.name);
    CHECK(ui::lint_layout(layout).text_overflow_ok);
    std::size_t cut = 0;
    for (const WidgetBox& w : layout.widgets) {
      CHECK(w.text_width_px <= w.available_text_width_px);
      cut += w.label.ends_with("\xE2\x80\xA6") ? 1U : 0U;
    }
    CHECK(cut >= 3U);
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

TEST_CASE("Larger system text grows the labels and still fits every scene", "[ui][layout][lint]") {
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
        if (!scene.state.overlay_visible) {
          continue;
        }
        // The top row holds its four labels side by side.
        CHECK(find(large.layout, "brand_title").rect.x + find(large.layout, "brand_title").rect.w <=
              find(large.layout, "tier_badge").rect.x);
        // Text grows, buttons do not, and TV ignores the setting.
        const WidgetBox before = find(normal, "preset_title");
        const WidgetBox after = find(large.layout, "preset_title");
        CHECK(after.text_density == Catch::Approx(before.text_density * (vp.is_tv ? 1.0F : scale)));
        CHECK(find(large.layout, "next").rect.h == find(normal, "next").rect.h);
        CHECK(find(large.layout, "next").text_density >= find(normal, "next").text_density);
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

} // namespace
} // namespace spectrae
