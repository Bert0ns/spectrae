#include "ui/scene_registry.hpp"

#include <utility>

namespace spectrae::ui {

std::vector<SceneSpec> default_scenes() {
  const std::vector<std::string> sample_titles{
      "Geiss - Cosmic Plasma",  "Rovastar - Solar Flare", "Flexi - Bass Mandala",
      "Unchained - Neon Pulse", "Aderrasi - Starfield",
  };

  std::vector<VisualItem> many_visuals;
  many_visuals.reserve(32);
  for (std::size_t i = 0; i < 32; ++i) {
    many_visuals.push_back(
        {.id = std::to_string(i),
         .title = sample_titles[i % sample_titles.size()] + " " + std::to_string(i + 1)});
  }
  const std::vector<VisualItem> few_visuals(many_visuals.begin(), many_visuals.begin() + 5);

  // The controls with a visual playing; each scene changes what it shows.
  const UiState playing{
      .screen = UiScreen::Controls,
      .visual_id = "0",
      .title = "molten glass wrap",
      .author = "shifter, Geiss",
      .seconds_left = 13,
      .ring_progress = 0.35F,
      .audio_source_label = "AUDIO: PLAYBACK CAPTURE",
  };
  const auto scene = [&playing](std::string id, std::string description, auto change) {
    UiState state = playing;
    change(state);
    return SceneSpec{.id = std::move(id),
                     .description = std::move(description),
                     .state = std::move(state),
                     .dpad_sequence = {}};
  };

  std::vector<SceneSpec> scenes{
      scene("controls", "The controls over a playing visual", [](UiState&) {}),
      scene("staying", "Stay on: white button, closed lock",
            [](UiState& s) {
              s.title = "Planet escher";
              s.author = "amandio c, flexi, martin";
              s.locked = true;
              s.seconds_left.reset();
              s.ring_progress = 0.0F;
            }),
      scene("liked", "Just liked: filled heart, message, and the large heart",
            [](UiState& s) {
              s.liked = true;
              s.message = UiMessage::Liked;
              s.heart = true;
            }),
      scene("long_names", "Names of more than 80 characters are cut",
            [](UiState& s) {
              s.title = "Flexi, Rovastar & Geiss - hyperkaleidoscope glow mix, extended remix for "
                        "very wide screens, second edition";
              s.author = "Unchained, Aderrasi, amandio c, shifter, martin, Zylot, Eo.S. and Phat "
                         "with a very long list of friends";
              s.pool = core::PlaybackPool::Everything;
              s.seconds_left = countdown_seconds(300.0);
            }),
      scene("message_undo", "Visual just hidden, with Undo above the controls",
            [](UiState& s) {
              s.message = UiMessage::Hidden;
              s.focused_id = "undo";
            }),
      SceneSpec{
          .id = "message_undo_alone",
          .description = "Undo outlives the controls",
          .state = UiState{.message = UiMessage::Hidden, .focused_id = "undo"},
          .dpad_sequence = {},
      },
      scene("spectrum_bars", "Spectrum bars: no visual to like or hold",
            [](UiState& s) {
              s.title = "Spectrum bars";
              s.author.clear();
              s.style = core::VisualStyle::Spectrum;
              s.can_switch_style = true;
              s.seconds_left.reset();
              s.ring_progress = 0.0F;
            }),
      scene("performance", "The performance readout at the top left",
            [](UiState& s) {
              s.show_performance = true;
              s.fps = 120.0F;
              s.internal_scale = 1.0F;
            }),
      scene("tooltip", "The pointer resting on Next",
            [](UiState& s) {
              s.hovered_id = "next";
              s.tooltip = true;
            }),
      SceneSpec{
          .id = "preset_drawer_open",
          .description = "Preset list open with selectable items",
          .state =
              UiState{
                  .screen = UiScreen::Library,
                  .visual_id = "4",
                  .title = "Unchained - Neon Pulse",
                  .liked = true,
                  .visuals = few_visuals,
                  .focused_id = "drawer_item_0",
              },
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "preset_drawer_scrolled",
          .description = "32 presets scrolled mid-list with the scrollbar",
          .state =
              UiState{
                  .screen = UiScreen::Library,
                  .visual_id = "4",
                  .title = many_visuals[4].title,
                  .visuals = many_visuals,
                  .drawer_scroll_offset = 180.0F,
                  .focused_id = "drawer_item_4",
              },
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "mood_sheet",
          .description = "What plays next: Everything selected, 20 s interval",
          .state = UiState{.screen = UiScreen::Mood,
                           .pool = core::PlaybackPool::Everything,
                           .interval_seconds = 20,
                           .mood_thumbnails = {"gallery:calm", "gallery:flow", "gallery:wild"},
                           .focused_id = "mood_calm"},
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "mood_calm_custom_pace",
          .description = "What plays next: Calm selected, non-standard 45 s interval",
          .state = UiState{.screen = UiScreen::Mood,
                           .pool = core::PlaybackPool::Calm,
                           .interval_seconds = 45,
                           .mood_thumbnails = {"gallery:calm", "gallery:flow", "gallery:wild"},
                           .focused_id = "mood_calm"},
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "more_sheet",
          .description = "More menu: Never show this again, Settings, and Close",
          .state = UiState{.screen = UiScreen::More, .focused_id = "more_hide"},
          .dpad_sequence = {},
      },
      scene("tv_dpad_focused", "Scripted D-pad key sequence Left, Right, Ok moving focus",
            [](UiState&) {}),
      SceneSpec{
          .id = "fullscreen_pure",
          .description = "Pure full-screen visualization: no controls or draw commands",
          .state = UiState{.visual_id = "0", .title = "molten glass wrap"},
          .dpad_sequence = {},
      },
  };
  for (SceneSpec& spec : scenes) {
    if (spec.id == "tv_dpad_focused") {
      spec.dpad_sequence = {DPadKey::Left, DPadKey::Right, DPadKey::Ok};
    }
  }
  return scenes;
}

SceneEvaluation evaluate_scene(const SceneSpec& scene, const Viewport& viewport) {
  const InputMode mode = default_input_mode(viewport);
  LayoutResult layout = compute_layout(scene.state, viewport, mode);

  std::vector<std::string> focus_chain;
  if (!layout.focused_id.empty()) {
    focus_chain.push_back(layout.focused_id);
  }

  if (!scene.dpad_sequence.empty()) {
    std::string cur = layout.focused_id;
    for (const DPadKey key : scene.dpad_sequence) {
      const DPadKey single[1]{key};
      cur = apply_dpad_sequence(layout, cur, single);
      if (!cur.empty()) {
        focus_chain.push_back(cur);
      }
    }
    UiState final_state = scene.state;
    final_state.focused_id = cur;
    layout = compute_layout(final_state, viewport, mode);
  }

  LintReport lint = lint_layout(layout);
  return SceneEvaluation{
      .layout = std::move(layout),
      .lint = std::move(lint),
      .focus_chain = std::move(focus_chain),
  };
}

} // namespace spectrae::ui
