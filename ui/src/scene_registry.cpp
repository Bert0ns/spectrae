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

  return {
      SceneSpec{
          .id = "overlay_default",
          .description = "Overlay visible with playing preset and normal audio capture",
          .state =
              UiState{
                  .screen = UiScreen::Controls,
                  .visual_id = "0",
                  .title = "Geiss - Cosmic Plasma",
                  .seconds_left = 13,
                  .audio_source_label = "AUDIO: PULSE MONITOR",
                  .focused_id = "play_pause_lock",
              },
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "overlay_favorite_locked",
          .description = "Hearted and locked preset with active audio capture badge",
          .state =
              UiState{
                  .screen = UiScreen::Controls,
                  .visual_id = "0",
                  .title = "Flexi - Bass Mandala",
                  .liked = true,
                  .locked = true,
                  .audio_source_label = "AUDIO: PLAYBACK CAPTURE",
                  .focused_id = "favorite",
              },
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "overlay_fallback_banner",
          .description = "AudioPlaybackCapture fallback banner active (Visualizer API)",
          .state =
              UiState{
                  .screen = UiScreen::Controls,
                  .visual_id = "0",
                  .title = "Rovastar - Solar Flare",
                  .can_switch_style = true,
                  .seconds_left = 13,
                  .fps = 58.0F,
                  .internal_scale = 0.75F,
                  .audio_source_label = "AUDIO: VISUALIZER(0)",
                  .audio_status_banner = "FALLBACK: Visualizer API active",
                  .focused_id = "play_pause_lock",
              },
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "preset_drawer_open",
          .description = "Preset list drawer open with selectable items",
          .state =
              UiState{
                  .screen = UiScreen::Library,
                  .visual_id = "4",
                  .title = "Unchained - Neon Pulse",
                  .tier = core::PresetTier::DesktopOnly,
                  .liked = true,
                  .visuals = few_visuals,
                  .audio_source_label = "AUDIO: PULSE MONITOR",
                  .focused_id = "drawer_item_0",
              },
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "message_undo",
          .description = "Visual just hidden, with Undo above the controls",
          .state =
              UiState{
                  .screen = UiScreen::Controls,
                  .visual_id = "0",
                  .title = "Geiss - Cosmic Plasma",
                  .can_switch_style = true,
                  .seconds_left = 20,
                  .message = UiMessage::Hidden,
                  .audio_source_label = "AUDIO: VISUALIZER(0)",
                  .focused_id = "undo",
              },
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "message_undo_alone",
          .description = "Undo outlives the controls",
          .state =
              UiState{
                  .visual_id = "0",
                  .title = "Geiss - Cosmic Plasma",
                  .message = UiMessage::Hidden,
                  .focused_id = "undo",
              },
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "spectrum_bars",
          .description = "Spectrum bars: no visual to like, hold, or hide",
          .state =
              UiState{
                  .screen = UiScreen::Controls,
                  .title = "Spectrum bars",
                  .style = core::VisualStyle::Spectrum,
                  .can_switch_style = true,
                  .audio_source_label = "AUDIO: VISUALIZER(0)",
                  .focused_id = "next",
              },
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "mood_sheet",
          .description = "A sheet without content yet: title and close button",
          .state = UiState{.screen = UiScreen::Mood, .focused_id = "close"},
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "preset_drawer_scrolled",
          .description = "Scrollable 32-preset drawer scrolled mid-list with visible scrollbar",
          .state =
              UiState{
                  .screen = UiScreen::Library,
                  .visual_id = "4",
                  .title = many_visuals[4].title,
                  .liked = true,
                  .can_switch_style = true,
                  .visuals = many_visuals,
                  .audio_source_label = "AUDIO: VISUALIZER(0)",
                  .drawer_scroll_offset = 180.0F,
                  .focused_id = "drawer_item_4",
              },
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "tv_dpad_focused",
          .description = "Scripted D-pad key sequence Right, Right, Ok moving focus",
          .state =
              UiState{
                  .screen = UiScreen::Controls,
                  .visual_id = "0",
                  .title = "Aderrasi - Starfield",
                  .seconds_left = 13,
                  .internal_scale = 0.85F,
                  .audio_source_label = "AUDIO: PLAYBACK CAPTURE",
                  .focused_id = "prev",
              },
          .dpad_sequence = {DPadKey::Right, DPadKey::Right, DPadKey::Ok},
      },
      SceneSpec{
          .id = "fullscreen_pure",
          .description = "Pure full-screen visualization: no HUD, buttons, or draw commands",
          .state =
              UiState{
                  .visual_id = "0",
                  .title = "Geiss - Cosmic Plasma",
                  .audio_source_label = "AUDIO: PULSE MONITOR",
              },
          .dpad_sequence = {},
      },
  };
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
