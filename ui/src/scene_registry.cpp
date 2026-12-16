#include "ui/scene_registry.hpp"

#include <utility>

namespace spectrae::ui {

std::vector<SceneSpec> default_scenes() {
  const std::vector<std::string> sample_presets{
      "Geiss - Cosmic Plasma",  "Rovastar - Solar Flare", "Flexi - Bass Mandala",
      "Unchained - Neon Pulse", "Aderrasi - Starfield",
  };

  std::vector<std::string> many_presets;
  many_presets.reserve(32);
  for (int i = 0; i < 32; ++i) {
    many_presets.push_back(sample_presets[static_cast<std::size_t>(i) % sample_presets.size()] +
                           " " + std::to_string(i + 1));
  }

  return {
      SceneSpec{
          .id = "overlay_default",
          .description = "Overlay visible with playing preset and normal audio capture",
          .state =
              UiState{
                  .overlay_visible = true,
                  .preset_name = "Geiss - Cosmic Plasma",
                  .preset_tier = "TV-SAFE",
                  .is_favorite = false,
                  .is_locked = false,
                  .audio_source_label = "AUDIO: PULSE MONITOR",
                  .audio_status_banner = "",
                  .fps = 60.0F,
                  .internal_scale = 1.0F,
                  .preset_drawer_open = false,
                  .drawer_presets = sample_presets,
                  .focused_id = "play_pause_lock",
              },
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "overlay_favorite_locked",
          .description = "Hearted and locked preset with active audio capture badge",
          .state =
              UiState{
                  .overlay_visible = true,
                  .preset_name = "Flexi - Bass Mandala",
                  .preset_tier = "TV-SAFE",
                  .is_favorite = true,
                  .is_locked = true,
                  .audio_source_label = "AUDIO: PLAYBACK CAPTURE",
                  .audio_status_banner = "",
                  .fps = 60.0F,
                  .internal_scale = 1.0F,
                  .preset_drawer_open = false,
                  .drawer_presets = sample_presets,
                  .focused_id = "favorite",
              },
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "overlay_fallback_banner",
          .description = "AudioPlaybackCapture fallback banner active (Visualizer API)",
          .state =
              UiState{
                  .overlay_visible = true,
                  .preset_name = "Rovastar - Solar Flare",
                  .preset_tier = "TV-SAFE",
                  .is_favorite = false,
                  .is_locked = false,
                  .audio_source_label = "AUDIO: VISUALIZER(0)",
                  .audio_status_banner = "FALLBACK: Visualizer API active",
                  .engine_label = "MILKDROP",
                  .fps = 58.0F,
                  .internal_scale = 0.75F,
                  .preset_drawer_open = false,
                  .drawer_presets = sample_presets,
                  .focused_id = "play_pause_lock",
              },
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "preset_drawer_open",
          .description = "Preset list drawer open with selectable items",
          .state =
              UiState{
                  .overlay_visible = true,
                  .preset_name = "Unchained - Neon Pulse",
                  .preset_tier = "DESKTOP",
                  .is_favorite = true,
                  .is_locked = false,
                  .audio_source_label = "AUDIO: PULSE MONITOR",
                  .audio_status_banner = "",
                  .fps = 60.0F,
                  .internal_scale = 1.0F,
                  .preset_drawer_open = true,
                  .drawer_presets = sample_presets,
                  .focused_id = "drawer_item_0",
              },
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "overlay_pinned",
          .description = "Overlay pinned permanently visible with active PINNED toggle",
          .state =
              UiState{
                  .overlay_visible = true,
                  .overlay_pinned = true,
                  .preset_name = "Geiss - Cosmic Plasma",
                  .preset_tier = "TV-SAFE",
                  .is_favorite = false,
                  .is_locked = false,
                  .audio_source_label = "AUDIO: VISUALIZER(0)",
                  .audio_status_banner = "",
                  .engine_label = "MILKDROP",
                  .fps = 60.0F,
                  .internal_scale = 1.0F,
                  .preset_drawer_open = false,
                  .drawer_presets = sample_presets,
                  .focused_id = "pin_overlay",
              },
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "preset_drawer_scrolled",
          .description = "Scrollable 32-preset drawer scrolled mid-list with visible scrollbar",
          .state =
              UiState{
                  .overlay_visible = true,
                  .overlay_pinned = true,
                  .preset_name = many_presets[4],
                  .preset_tier = "TV-SAFE",
                  .is_favorite = true,
                  .is_locked = false,
                  .audio_source_label = "AUDIO: VISUALIZER(0)",
                  .audio_status_banner = "",
                  .engine_label = "MILKDROP",
                  .fps = 60.0F,
                  .internal_scale = 1.0F,
                  .preset_drawer_open = true,
                  .drawer_scroll_offset = 180.0F,
                  .drawer_presets = many_presets,
                  .focused_id = "drawer_item_4",
              },
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "tv_dpad_focused",
          .description = "Scripted D-pad key sequence Right, Right, Ok moving focus",
          .state =
              UiState{
                  .overlay_visible = true,
                  .preset_name = "Aderrasi - Starfield",
                  .preset_tier = "TV-SAFE",
                  .is_favorite = false,
                  .is_locked = false,
                  .audio_source_label = "AUDIO: PLAYBACK CAPTURE",
                  .audio_status_banner = "",
                  .fps = 60.0F,
                  .internal_scale = 0.85F,
                  .preset_drawer_open = false,
                  .drawer_presets = sample_presets,
                  .focused_id = "prev",
              },
          .dpad_sequence = {DPadKey::Right, DPadKey::Right, DPadKey::Ok},
      },
      SceneSpec{
          .id = "fullscreen_pure",
          .description = "Pure full-screen visualization: no HUD, buttons, or draw commands",
          .state =
              UiState{
                  .overlay_visible = false,
                  .fullscreen = true,
                  .preset_name = "Geiss - Cosmic Plasma",
                  .preset_tier = "TV-SAFE",
                  .audio_source_label = "AUDIO: PULSE MONITOR",
                  .drawer_presets = sample_presets,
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
