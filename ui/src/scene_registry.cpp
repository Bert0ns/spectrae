#include "ui/scene_registry.hpp"

#include <algorithm>
#include <array>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

namespace spectrae::ui {

namespace {

// Stands in for the host's license files: ui/ reads none.
std::shared_ptr<const AppInfo> sample_app_info(bool with_texts) {
  std::string file =
      "Spectrae\n========\n\n"
      "Copyright (C) 2026 Davide Bertoni\n"
      "License: GNU Affero General Public License, Version 3 only (AGPL-3.0-only)\n"
      "Source: https://github.com/Bert0ns/spectrae/blob/master/hosts/android/app/src/"
      "main/assets/licenses/NOTICE.txt\n";
  for (int i = 1; i <= 40; ++i) {
    file += "\nLibrary " + std::to_string(i) +
            " (BSD-3-Clause)\n-------------------------\n\n"
            "Redistribution and use in source and binary forms, with or without modification,\n"
            "are permitted provided that the following conditions are met:\n\n"
            "  * Redistributions of source code must retain the above copyright notice,\n"
            "    this list of conditions and the following disclaimer.\n";
  }
  const auto text = with_texts ? std::make_shared<const LongText>(file) : nullptr;
  return std::make_shared<const AppInfo>(AppInfo{
      .version = with_texts ? "0.2.0" : "0.2.0-dev (abc1234, modified)",
      .licenses = {{.title = words::kAgpl, .about = words::kAgplAbout, .text = text},
                   {.title = words::kLgpl, .about = words::kLgplAbout, .text = text},
                   {.title = words::kNotices, .about = words::kNoticesAbout, .text = text}},
  });
}

} // namespace

std::vector<SceneSpec> default_scenes() {
  const std::shared_ptr<const AppInfo> app_info = sample_app_info(true);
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
  std::vector<VisualItem> some_hidden = many_visuals;
  for (std::size_t i = 0; i < some_hidden.size(); ++i) {
    some_hidden[i].hidden = i % 3U == 0U;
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
      .audio_source_label = "AUDIO: VISUALIZER(0)",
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
      scene("last_resort", "Everything is hidden: Spectrum bars play and cannot be hidden",
            [](UiState& s) {
              s.title = "Spectrum bars";
              s.author.clear();
              s.can_hide = false;
            }),
      scene("hide_focused", "The focus on Never show this preset again; TV spells it out",
            [](UiState& s) {
              s.focused_id = "hide";
              s.focus_visible = true;
            }),
      scene("hide_tooltip", "The pointer resting on Never show this preset again",
            [](UiState& s) {
              s.hovered_id = "hide";
              s.tooltip = true;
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
          .id = "library_hidden",
          .description = "Hidden visuals: a press restores one, Restore all is above them",
          .state =
              UiState{
                  .screen = UiScreen::Library,
                  .visual_id = "1",
                  .title = some_hidden[1].title,
                  .visuals = some_hidden,
                  .skip_flashing = true,
                  .library_filter = LibraryFilter::Hidden,
                  .library_chip_scroll_offset = 100000.0F,
                  .focused_id = "library_chip_hidden",
              },
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "library_hidden_restored",
          .description = "One hidden visual just restored, with Undo; the focus on Restore all",
          .state =
              UiState{
                  .screen = UiScreen::Library,
                  .visual_id = "1",
                  .title = some_hidden[1].title,
                  .visuals = {some_hidden[0], some_hidden[1], some_hidden[2], some_hidden[3]},
                  .library_filter = LibraryFilter::Hidden,
                  .message = UiMessage::Restored,
                  .custom_message = "Restored: Cerebral Demons",
                  .library_chip_scroll_offset = 100000.0F,
                  .focused_id = "library_restore_all",
                  .focus_visible = true,
              },
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "library_empty_hidden",
          .description = "Nothing hidden: the text names the button that hides, with its icon",
          .state =
              UiState{
                  .screen = UiScreen::Library,
                  .visual_id = "0",
                  .title = many_visuals[0].title,
                  .visuals = many_visuals,
                  .library_filter = LibraryFilter::Hidden,
                  .library_chip_scroll_offset = 100000.0F,
                  .focused_id = "library_chip_hidden",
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
          .description = "Settings from More: Sound, then Playback",
          .state =
              UiState{
                  .screen = UiScreen::Settings,
                  .hidden_count = 2,
                  .exportable_count = 5,
                  .fps = 120.0F,
                  .internal_scale = 1.0F,
                  .audio_source_label = "AUDIO: VISUALIZER(0)",
                  .focused_id = "settings_listening",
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
                  .frame_limit_fps = 60,
                  .fps = 120.0F,
                  .internal_scale = 1.0F,
                  .show_performance = true,
                  .audio_source_label = "AUDIO: VISUALIZER(0)",
                  .app_info = app_info,
                  .focused_id = "settings_about",
              },
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "settings_restored",
          .description = "Restore all just pressed on TV: its message with Undo over Settings",
          .state =
              UiState{
                  .screen = UiScreen::Settings,
                  .message = UiMessage::Restored,
                  .custom_message = "Restored 12 visuals",
                  .audio_source_label = "AUDIO: VISUALIZER(0)",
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
                  .audio_source_label = "AUDIO: VISUALIZER(0)",
                  .settings_scroll_offset = 100000.0F,
                  .focused_id = "settings_performance",
              },
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "about",
          .description =
              "About: version, source code, privacy policy, the flashing warning, and the licenses",
          .state = UiState{.screen = UiScreen::About, .app_info = app_info},
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "about_privacy",
          .description = "About with the privacy policy focused",
          .state = UiState{.screen = UiScreen::About,
                           .app_info = app_info,
                           .focused_id = "about_privacy",
                           .focus_visible = true},
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "about_scrolled",
          .description = "The end of About, the last license focused",
          .state = UiState{.screen = UiScreen::About,
                           .about_scroll_offset = 100000.0F,
                           .app_info = app_info,
                           .focused_id = license_row_id(2),
                           .focus_visible = true},
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "about_no_browser",
          .description = "About in a source build without license files, after no browser opened",
          .state = UiState{.screen = UiScreen::About,
                           .message = UiMessage::Custom,
                           .custom_message = "Could not open a browser",
                           .app_info = sample_app_info(false)},
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "license",
          .description = "The start of a license text",
          .state = UiState{.screen = UiScreen::License, .app_info = app_info, .license = 2},
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "license_scrolled",
          .description = "A license text scrolled to its middle, lines cut at both edges",
          .state = UiState{.screen = UiScreen::License,
                           .license_scroll_offset = 1010.0F,
                           .app_info = app_info,
                           .license = 2},
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "sound_source",
          .description = "Listening to audio source picker sheet",
          .state =
              UiState{
                  .screen = UiScreen::SoundSource,
                  .audio_source_label = "AUDIO: VISUALIZER(0)",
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
          .id = "settings_vsync",
          .description = "Settings on desktop: the V-sync switch, and the 30 fps limit focused",
          .state = UiState{.screen = UiScreen::Settings,
                           .vsync = true,
                           .frame_limit_fps = 30,
                           .settings_scroll_offset = 100000.0F,
                           .app_info = app_info,
                           .focused_id = "frame_limit_30",
                           .focus_visible = true},
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "settings_vsync_refused",
          .description = "Settings on desktop: the driver keeps v-sync on, so there is no switch",
          .state = UiState{.screen = UiScreen::Settings,
                           .vsync = true,
                           .vsync_refused = true,
                           .settings_scroll_offset = 100000.0F,
                           .app_info = app_info,
                           .focused_id = "settings_about"},
          .dpad_sequence = {},
      },
      SceneSpec{
          .id = "settings_no_import",
          .description = "Settings without OpenGL: Add visuals says why it has no button",
          .state = UiState{.screen = UiScreen::Settings,
                           .import_supported = false,
                           .settings_scroll_offset = 100000.0F,
                           .app_info = app_info,
                           .focused_id = "settings_about"},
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
  // The screens with the most words again in Italian, whose texts are about a quarter longer.
  constexpr std::array<std::string_view, 13> kItalian{
      "controls",
      "hide_focused",
      "library_first_page",
      "library_empty_hidden",
      "mood_calm_custom_pace",
      "settings_top",
      "settings_scrolled",
      "settings_no_import",
      "about",
      "sound_source",
      "first_run",
      "no_sound_permission",
      "start_hint",
  };
  for (const std::string_view id : kItalian) {
    SceneSpec italian = *std::find_if(scenes.begin(), scenes.end(),
                                      [id](const SceneSpec& scene) { return scene.id == id; });
    italian.id += "_it";
    italian.description += " (Italian)";
    italian.state.language = Language::Italian;
    scenes.push_back(std::move(italian));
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
  } else if (scene.id.starts_with("settings_scrolled") &&
             layout.settings_scroll.max_scroll > 0.0F) {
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
