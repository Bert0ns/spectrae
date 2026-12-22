#include "ui/scene_registry.hpp"

#include <utility>

namespace spectrae::ui {

std::vector<SceneSpec> default_scenes() {
  struct SampleMeta {
    const char* title;
    const char* author;
    core::Mood mood;
    bool liked;
    bool flashing;
  };
  const std::vector<SampleMeta> samples{
      {"molten glass wrap", "shifter, Geiss", core::Mood::Flow, true, false},
      {"Fractual dancer", "Shifter, EoS, Phat", core::Mood::Wild, true, true},
      {"Mash-Up Sphere Xibit", "AdamFX, Geiss", core::Mood::Calm, false, false},
      {"Mashup (13)", "Royal", core::Mood::Flow, false, false},
      {"Cerebral Demons", "Krash, Rovastar", core::Mood::Wild, false, true},
      {"Surface Turbulence", "Martin, QBikal", core::Mood::Calm, false, false},
      {"submarine", "fiShbRaiN", core::Mood::Calm, true, false},
      {"starburst 05 phasing", "EoS", core::Mood::Flow, true, false},
  };

  std::vector<VisualItem> many_visuals;
  many_visuals.reserve(32);
  for (std::size_t i = 0; i < 32; ++i) {
    const SampleMeta& s = samples[i % samples.size()];
    many_visuals.push_back({
        .id = std::to_string(i),
        .title = i < samples.size() ? std::string(s.title)
                                    : std::string(s.title) + " " + std::to_string(i + 1),
        .author = s.author,
        .mood = s.mood,
        .liked = s.liked,
        .flashing = s.flashing,
        .thumbnail = "gallery_thumb_" + std::to_string(i),
    });
  }
  // The visual the app draws itself comes after the pack.
  many_visuals.back().title = "Spectrum bars";
  many_visuals.back().author.clear();
  many_visuals.back().mood = core::Mood::Calm;
  std::vector<VisualItem> unliked_visuals = many_visuals;
  for (VisualItem& item : unliked_visuals) {
    item.liked = false;
  }
  std::vector<VisualItem> missing_thumb_visuals = many_visuals;
  for (std::size_t i = 0; i < missing_thumb_visuals.size(); ++i) {
    missing_thumb_visuals[i].thumbnail = (i % 2U == 0U) ? "" : "missing_thumb_" + std::to_string(i);
  }

  std::vector<AudioDeviceOption> many_devices;
  for (int i = 1; i <= 12; ++i) {
    many_devices.push_back(
        {.id = std::to_string(i), .label = "Output device " + std::to_string(i)});
  }

  // The controls with a visual playing; each scene changes what it shows.
  const UiState playing{
      .screen = UiScreen::Controls,
      .visual_id = "0",
      .title = "molten glass wrap",
      .author = "shifter, Geiss",
      .seconds_left = 13,
      .ring_progress = 0.35F,
      .music_controls = true,
      .music_playing = true,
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
      scene("staying", "Stay on: orange outline, filled pin",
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
              s.custom_message = "Hidden: Cerebral Demons";
              s.focused_id = "undo";
            }),
      scene("message_hidden_long", "A long hidden name is cut and leaves Undo in place",
            [](UiState& s) {
              s.message = UiMessage::Hidden;
              s.custom_message = "Hidden: Flexi, Rovastar & Geiss - hyperkaleidoscope glow mix, "
                                 "extended remix for very wide screens, second edition";
              s.focused_id = "undo";
            }),
      SceneSpec{
          .id = "message_undo_alone",
          .description = "Undo outlives the controls",
          .state = UiState{.message = UiMessage::Hidden,
                           .custom_message = "Hidden: molten glass wrap",
                           .focused_id = "undo"},
          .dpad_sequence = {},
      },
      scene("spectrum_bars", "Spectrum bars play like any visual, liked and without an author",
            [](UiState& s) {
              s.title = "Spectrum bars";
              s.author.clear();
              s.liked = true;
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
      scene("music_paused", "Music paused: the button offers Play (desktop cannot tell)",
            [](UiState& s) { s.music_playing = false; }),
      scene("music_unsupported", "A host without music controls: no row, no gap",
            [](UiState& s) { s.music_controls = false; }),
      scene("music_focused", "The keyboard focus on Play or pause",
            [](UiState& s) {
              s.focused_id = "music_play_pause";
              s.focus_visible = true;
            }),
      scene("music_tooltip", "The pointer resting on Next song",
            [](UiState& s) {
              s.hovered_id = "music_next";
              s.tooltip = true;
            }),
      SceneSpec{
          .id = "library_first_page",
          .description = "Thumbnail library first page with chips, playing outline, and Flashes",
          .state =
              UiState{
                  .screen = UiScreen::Library,
                  .visual_id = "0",
                  .title = many_visuals[0].title,
                  .author = many_visuals[0].author,
                  .liked = true,
                  .visuals = many_visuals,
                  .skip_flashing = true,
                  .library_filter = LibraryFilter::All,
                  .focused_id = "library_card_0",
              },
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "library_scrolled",
          .description = "Thumbnail library scrolled mid-list",
          .state =
              UiState{
                  .screen = UiScreen::Library,
                  .visual_id = "8",
                  .title = many_visuals[8].title,
                  .author = many_visuals[8].author,
                  .visuals = many_visuals,
                  .library_filter = LibraryFilter::All,
                  .library_scroll_offset = 400.0F,
              },
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "library_liked",
          .description = "Thumbnail library filtered to Liked visuals",
          .state =
              UiState{
                  .screen = UiScreen::Library,
                  .visual_id = "0",
                  .title = many_visuals[0].title,
                  .author = many_visuals[0].author,
                  .liked = true,
                  .visuals = many_visuals,
                  .library_filter = LibraryFilter::Liked,
                  .focused_id = "library_chip_liked",
              },
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "library_empty_liked",
          .description = "Thumbnail library Liked filter when nothing is liked yet",
          .state =
              UiState{
                  .screen = UiScreen::Library,
                  .visual_id = "0",
                  .title = unliked_visuals[0].title,
                  .visuals = unliked_visuals,
                  .library_filter = LibraryFilter::Liked,
                  .focused_id = "library_chip_liked",
              },
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "library_missing_thumbnails",
          .description = "Thumbnail library with missing thumbnails showing name placeholders",
          .state =
              UiState{
                  .screen = UiScreen::Library,
                  .visual_id = "0",
                  .title = missing_thumb_visuals[0].title,
                  .visuals = missing_thumb_visuals,
                  .library_filter = LibraryFilter::All,
                  .focused_id = "library_card_0",
              },
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "library_spectrum_bars",
          .description = "The end of the library: Spectrum bars is a card like the others",
          .state =
              UiState{
                  .screen = UiScreen::Library,
                  .visual_id = "31",
                  .title = many_visuals[31].title,
                  .visuals = many_visuals,
                  .library_filter = LibraryFilter::All,
                  .library_scroll_offset = 100000.0F,
                  .focused_id = "library_card_31",
              },
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "library_navigated",
          .description = "Library after Down, Right, Right, Down: on TV the focus walks the rows",
          .state =
              UiState{
                  .screen = UiScreen::Library,
                  .visual_id = "2",
                  .title = many_visuals[2].title,
                  .author = many_visuals[2].author,
                  .visuals = many_visuals,
                  .skip_flashing = true,
                  .library_filter = LibraryFilter::All,
              },
          .dpad_sequence = {DPadKey::Down, DPadKey::Right, DPadKey::Right, DPadKey::Down},
      },
      SceneSpec{
          .id = "start_hint",
          .description = "The one-time TV hint with the remote's keys",
          .state = UiState{.start_hint = true},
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
          .id = "settings_top",
          .description = "Settings from More: Never show this again first, then Sound and Playback",
          .state =
              UiState{
                  .screen = UiScreen::Settings,
                  .hidden_count = 2,
                  .exportable_count = 5,
                  .fps = 120.0F,
                  .internal_scale = 1.0F,
                  .audio_source_label = "AUDIO: PLAYBACK CAPTURE",
                  .focused_id = "settings_hide",
              },
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "settings_scrolled",
          .description = "Settings screen scrolled to the bottom",
          .state =
              UiState{
                  .screen = UiScreen::Settings,
                  .hidden_count = 2,
                  .exportable_count = 5,
                  .skip_flashing = true,
                  .keep_screen_clean = false,
                  .bass_reaction_percent = 130,
                  .fps = 120.0F,
                  .internal_scale = 1.0F,
                  .show_performance = true,
                  .audio_source_label = "AUDIO: PLAYBACK CAPTURE",
                  .focused_id = "settings_performance",
              },
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "settings_restored",
          .description = "Restore all just pressed: its message with Undo over Settings",
          .state =
              UiState{
                  .screen = UiScreen::Settings,
                  .message = UiMessage::Restored,
                  .custom_message = "Restored 12 visuals",
                  .audio_source_label = "AUDIO: PLAYBACK CAPTURE",
                  .settings_scroll_offset = 100000.0F,
                  .focused_id = "undo",
              },
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "settings_nothing_to_act_on",
          .description = "Nothing liked or hidden: those rows say so and have no button",
          .state =
              UiState{
                  .screen = UiScreen::Settings,
                  .audio_source_label = "AUDIO: PLAYBACK CAPTURE",
                  .settings_scroll_offset = 100000.0F,
                  .focused_id = "settings_performance",
              },
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "sound_source",
          .description = "Listening to audio source picker sheet",
          .state =
              UiState{
                  .screen = UiScreen::SoundSource,
                  .audio_source = core::AudioInput::Device,
                  .audio_source_label = "AUDIO: PLAYBACK CAPTURE",
                  .focused_id = "sound_device_0",
              },
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "sound_source_many",
          .description = "Listening to with more output devices than fit (desktop), scrolled",
          .state =
              UiState{
                  .screen = UiScreen::SoundSource,
                  .output_device = "8",
                  .audio_output_devices = many_devices,
                  .sound_source_scroll_offset = 300.0F,
                  .focused_id = "sound_device_7",
                  .focus_visible = true,
              },
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "first_run",
          .description = "First-run warning, flashing switch off, and start actions",
          .state = UiState{.screen = UiScreen::FirstRun},
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "first_run_skip_flashing",
          .description = "First-run screen with Skip flashing visuals enabled",
          .state = UiState{.screen = UiScreen::FirstRun, .skip_flashing = true},
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "no_sound",
          .description = "No sound yet sheet shown after 10 seconds of silence",
          .state = UiState{.screen = UiScreen::NoSound},
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "no_sound_permission",
          .description = "No sound yet sheet when microphone permission is missing",
          .state = UiState{.screen = UiScreen::NoSound, .audio_permission_missing = true},
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "focus_stay_on",
          .description = "Stay on and focused, the like outlined too",
          .state = UiState{.screen = UiScreen::Controls,
                           .visual_id = "0",
                           .title = "molten glass wrap",
                           .author = "martin",
                           .liked = true,
                           .locked = true,
                           .music_controls = true,
                           .music_playing = true,
                           .focused_id = "play_pause_lock",
                           .focus_visible = true},
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "focus_mood_button",
          .description = "The mood button focused",
          .state = UiState{.screen = UiScreen::Controls,
                           .visual_id = "0",
                           .title = "molten glass wrap",
                           .author = "martin",
                           .seconds_left = 13,
                           .music_controls = true,
                           .music_playing = true,
                           .focused_id = "mood",
                           .focus_visible = true},
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "focus_pool_selected",
          .description = "What plays next: Liked selected and focused",
          .state = UiState{.screen = UiScreen::Mood,
                           .pool = core::PlaybackPool::Liked,
                           .interval_seconds = 20,
                           .mood_thumbnails = {"gallery:calm", "gallery:flow", "gallery:wild"},
                           .focused_id = "pool_liked",
                           .focus_visible = true},
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "focus_switch_on",
          .description = "Settings: a switch that is on and focused",
          .state = UiState{.screen = UiScreen::Settings,
                           .skip_flashing = true,
                           .focused_id = "settings_skip_flashing",
                           .focus_visible = true},
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "focus_switch_off",
          .description = "Settings: a switch that is off and focused",
          .state = UiState{.screen = UiScreen::Settings,
                           .focused_id = "settings_keep_clean",
                           .focus_visible = true},
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "focus_bass_slider",
          .description = "Settings: the bass slider focused",
          .state = UiState{.screen = UiScreen::Settings,
                           .bass_reaction_percent = 130,
                           .focused_id = "settings_bass_slider",
                           .focus_visible = true},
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
  UiState effective_state = scene.state;
  // The gallery plays the host: only the phone host has a microphone, not the desktop or a TV.
  effective_state.microphone_supported = mode == InputMode::Touch;
  if (mode == InputMode::Pointer) {
    effective_state.music_playing.reset(); // Windows media keys give no answer.
  }
  LayoutResult layout = compute_layout(effective_state, viewport, mode);
  if (scene.id == "library_scrolled" && layout.library_scroll.max_scroll > 0.0F) {
    effective_state.library_scroll_offset =
        std::min(layout.library_scroll.max_scroll, layout.library_scroll.row_stride * 3.0F);
    layout = compute_layout(effective_state, viewport, mode);
  } else if (scene.id == "settings_scrolled" && layout.settings_scroll.max_scroll > 0.0F) {
    effective_state.settings_scroll_offset = layout.settings_scroll.max_scroll;
    layout = compute_layout(effective_state, viewport, mode);
  }

  if (scene.id == "focus_switch_off") {
    // Brings the row into view, as the host does.
    const Rect view = layout.settings_scroll.content_rect;
    for (const WidgetBox& w : layout.widgets) {
      const float below = w.rect.y + w.rect.h + layout.focus_outset_px - (view.y + view.h);
      if (w.id == layout.focused_id && below > 0.0F) {
        effective_state.settings_scroll_offset += below;
        layout = compute_layout(effective_state, viewport, mode);
        break;
      }
    }
  }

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
    UiState final_state = effective_state;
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
