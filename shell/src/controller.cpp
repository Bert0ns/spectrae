#include "shell/controller.hpp"

#include "core/preset_catalog.hpp"
#include "shell/host_support.hpp"
#include "ui/layout.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <optional>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace spectrae::shell {
namespace {

using ui::UiAction;
using ui::UiMessage;
using ui::UiScreen;

constexpr double kHeartSeconds = 0.7;
constexpr double kStartHintSeconds = 8.0;
constexpr double kMotionSeconds = 0.22;
constexpr double kTooltipSeconds = 0.5;
constexpr double kCursorSeconds = 2.0;
constexpr double kDoublePressSeconds = 0.4;
// How much of the strip past a chip comes into view with it.
constexpr float kChipPeekDp = 36.0F;
// How much of the visible text of a license an arrow key moves.
constexpr float kLicenseKeyScroll = 0.5F;
// Also the time a player gets to follow a press before the button shows its new state.
constexpr double kMusicPollSeconds = 0.5;
// The faintest an open surface is drawn.
constexpr double kRevealFloor = 0.05;

// Compares what the layout of the open screen draws. `ring_progress` and `reveals` are left
// out: renderers read them when they draw. `visuals_same` tracks changes to `state_.visuals`
// without deep-comparing or copying the vector.
bool same_overlay_content(const ui::UiState& a, const ui::UiState& b, bool visuals_same) {
  if (a.language != b.language || a.screen != b.screen || a.message != b.message ||
      a.custom_message != b.custom_message || a.heart != b.heart || a.start_hint != b.start_hint ||
      a.focused_id != b.focused_id || a.focus_visible != b.focus_visible ||
      a.hovered_id != b.hovered_id || a.tooltip != b.tooltip || a.leaving != b.leaving ||
      a.show_performance != b.show_performance) {
    return false;
  }
  if (b.show_performance && !ui::is_sheet(b.screen) &&
      (a.fps != b.fps || a.internal_scale != b.internal_scale ||
       a.audio_source_label != b.audio_source_label)) {
    return false;
  }
  if (a.screen == UiScreen::Controls) {
    return a.visual_id == b.visual_id && a.title == b.title && a.author == b.author &&
           a.liked == b.liked && a.locked == b.locked && a.pool == b.pool &&
           a.can_hide == b.can_hide && a.seconds_left == b.seconds_left &&
           a.fullscreen == b.fullscreen && a.music_controls == b.music_controls &&
           a.music_playing == b.music_playing;
  }
  switch (a.screen) {
  case UiScreen::None:
  case UiScreen::Controls:
    return true;
  case UiScreen::FirstRun:
    return a.skip_flashing == b.skip_flashing;
  case UiScreen::NoSound:
    return a.audio_permission_missing == b.audio_permission_missing;
  case UiScreen::Library:
    return a.visual_id == b.visual_id && visuals_same && a.skip_flashing == b.skip_flashing &&
           a.library_filter == b.library_filter &&
           a.library_scroll_offset == b.library_scroll_offset &&
           a.library_chip_scroll_offset == b.library_chip_scroll_offset &&
           a.tv_row_columns == b.tv_row_columns && a.tv_row_scroll == b.tv_row_scroll;
  case UiScreen::Mood:
    return a.pool == b.pool && a.interval_seconds == b.interval_seconds &&
           a.mood_thumbnails == b.mood_thumbnails;
  case UiScreen::Settings:
    return a.app_info == b.app_info && a.pool == b.pool &&
           a.interval_seconds == b.interval_seconds && a.hidden_count == b.hidden_count &&
           a.liked_count == b.liked_count && a.exportable_count == b.exportable_count &&
           a.import_supported == b.import_supported && a.skip_flashing == b.skip_flashing &&
           a.keep_screen_clean == b.keep_screen_clean &&
           a.bass_reaction_percent == b.bass_reaction_percent && a.demo_mode == b.demo_mode &&
           a.output_device == b.output_device && a.audio_output_devices == b.audio_output_devices &&
           a.audio_permission_missing == b.audio_permission_missing &&
           a.audio_source_label == b.audio_source_label &&
           a.audio_status_banner == b.audio_status_banner && a.fps == b.fps &&
           a.internal_scale == b.internal_scale && a.vsync == b.vsync &&
           a.vsync_refused == b.vsync_refused && a.frame_limit_fps == b.frame_limit_fps &&
           a.settings_scroll_offset == b.settings_scroll_offset;
  case UiScreen::SoundSource:
    return a.sound_source_scroll_offset == b.sound_source_scroll_offset &&
           a.audio_source_label == b.audio_source_label && a.demo_mode == b.demo_mode &&
           a.output_device == b.output_device && a.audio_output_devices == b.audio_output_devices;
  case UiScreen::About:
    return a.app_info == b.app_info && a.about_scroll_offset == b.about_scroll_offset;
  case UiScreen::License:
    return a.app_info == b.app_info && a.license == b.license &&
           a.license_scroll_offset == b.license_scroll_offset;
  }
  return true;
}

void copy_without_library_data(ui::UiState& dst, ui::UiState& src) {
  auto visuals = std::move(src.visuals);
  auto cache = std::move(src.library_cache);
  dst = src;
  src.visuals = std::move(visuals);
  src.library_cache = std::move(cache);
  dst.visuals.clear();
  dst.library_cache.reset();
}

bool contains(const ui::Rect& rect, float x, float y) {
  return x >= rect.x && y >= rect.y && x < rect.x + rect.w && y < rect.y + rect.h;
}

const std::string& title_of(const core::PresetMetadata& preset) {
  return preset.name.empty() ? preset.id : preset.name;
}

bool hit_widget(const ui::WidgetBox& widget, float x, float y) {
  if (!widget.visible || widget.passive || !contains(widget.rect, x, y)) {
    return false;
  }
  if (widget.clip_rect.has_value() && !contains(*widget.clip_rect, x, y)) {
    return false;
  }
  return true;
}

KeyBinding ui_action(UiAction action, ui::UiActionArgs args = {}) {
  return {KeyBinding::Kind::Ui, action, std::move(args)};
}

KeyBinding open_action(UiScreen screen) {
  return ui_action(UiAction::OpenScreen, {.screen = screen});
}

std::optional<KeyBinding> action_for_widget(std::string_view id) {
  if (id == "prev") {
    return ui_action(UiAction::PrevPreset);
  }
  if (id == "next") {
    return ui_action(UiAction::NextPreset);
  }
  if (id == "play_pause_lock") {
    return ui_action(UiAction::ToggleLock);
  }
  if (id == "favorite") {
    return ui_action(UiAction::ToggleFavorite);
  }
  if (id == "hide") {
    return ui_action(UiAction::HideVisual);
  }
  if (id == "presets_drawer") {
    return open_action(UiScreen::Library);
  }
  if (id == "more") {
    return open_action(UiScreen::Settings);
  }
  if (id == "music_prev") {
    return ui_action(UiAction::PreviousSong);
  }
  if (id == "music_play_pause") {
    return ui_action(UiAction::PlayPauseMusic);
  }
  if (id == "music_next") {
    return ui_action(UiAction::NextSong);
  }
  if (id == "mood") {
    return open_action(UiScreen::Mood);
  }
  if (id == "mood_calm") {
    return ui_action(UiAction::SetPool, {.pool = core::PlaybackPool::Calm});
  }
  if (id == "mood_flow") {
    return ui_action(UiAction::SetPool, {.pool = core::PlaybackPool::Flow});
  }
  if (id == "mood_wild") {
    return ui_action(UiAction::SetPool, {.pool = core::PlaybackPool::Wild});
  }
  if (id == "pool_everything") {
    return ui_action(UiAction::SetPool, {.pool = core::PlaybackPool::Everything});
  }
  if (id == "pool_liked") {
    return ui_action(UiAction::SetPool, {.pool = core::PlaybackPool::Liked});
  }
  if (id == "pace_10") {
    return ui_action(UiAction::SetPace, {.seconds = 10});
  }
  if (id == "pace_20") {
    return ui_action(UiAction::SetPace, {.seconds = 20});
  }
  if (id == "pace_60") {
    return ui_action(UiAction::SetPace, {.seconds = 60});
  }
  if (id == "pace_300") {
    return ui_action(UiAction::SetPace, {.seconds = 300});
  }
  if (id == "settings_mood") {
    return open_action(UiScreen::Mood);
  }
  if (id == "settings_skip_flashing") {
    return ui_action(UiAction::ToggleSkipFlashing);
  }
  if (id == "settings_keep_clean") {
    return ui_action(UiAction::ToggleKeepScreenClean);
  }
  if (id == "settings_add_visuals") {
    return ui_action(UiAction::ImportVisuals);
  }
  if (id == "settings_export_liked") {
    return ui_action(UiAction::ExportLiked);
  }
  if (id == "settings_restore_hidden" || id == "library_restore_all") {
    return ui_action(UiAction::UnhideAll);
  }
  if (id == "settings_performance") {
    return ui_action(UiAction::ToggleShowPerformance);
  }
  if (id == "settings_vsync") {
    return ui_action(UiAction::ToggleVsync);
  }
  for (const ui::FrameLimitChoice& choice : ui::kFrameLimitChoices) {
    if (id == choice.id) {
      return ui_action(UiAction::SetFrameLimit, {.fps = choice.fps});
    }
  }
  if (id == "settings_about") {
    return open_action(UiScreen::About);
  }
  if (id == "about_source") {
    return ui_action(UiAction::OpenSourceCode);
  }
  if (id == "about_privacy") {
    return ui_action(UiAction::OpenPrivacyPolicy);
  }
  if (const std::optional<std::size_t> license = ui::license_row_index(id)) {
    return ui_action(UiAction::OpenScreen, {.screen = UiScreen::License, .license = *license});
  }
  if (id == "sound_microphone") {
    return ui_action(UiAction::UseMicrophone);
  }
  if (id == "sound_demo_beat") {
    return ui_action(UiAction::StartDemoBeat);
  }
  if (id == "fullscreen") {
    return ui_action(UiAction::ToggleFullscreen);
  }
  if (id == "close") {
    return ui_action(UiAction::CloseScreen);
  }
  if (id == "undo") {
    return ui_action(UiAction::Undo);
  }
  if (id == "skip_flashing") {
    return ui_action(UiAction::ToggleSkipFlashing);
  }
  if (id == "allow_and_start") {
    return ui_action(UiAction::AcceptFirstRun);
  }
  if (id == "demo_beat") {
    return ui_action(UiAction::StartDemoBeat);
  }
  if (id == "allow_access") {
    return ui_action(UiAction::AllowAudioAccess);
  }
  if (id == "use_microphone") {
    return ui_action(UiAction::UseMicrophone);
  }
  if (id == "got_it") {
    return ui_action(UiAction::DismissNoSound);
  }
  return std::nullopt;
}

std::optional<ui::DPadKey> arrow(Key key) {
  switch (key) {
  case Key::Up:
    return ui::DPadKey::Up;
  case Key::Down:
    return ui::DPadKey::Down;
  case Key::Left:
    return ui::DPadKey::Left;
  case Key::Right:
    return ui::DPadKey::Right;
  default:
    return std::nullopt;
  }
}

constexpr int kBassReactionStep = 10;

int clamp_bass_reaction(int percent) {
  return std::clamp(percent, core::kMinBassReactionPercent, core::kMaxBassReactionPercent);
}

std::optional<std::size_t> parse_sound_device_index(std::string_view id) {
  constexpr std::string_view kPrefix = "sound_device_";
  if (!id.starts_with(kPrefix)) {
    return std::nullopt;
  }
  const std::string_view suffix = id.substr(kPrefix.size());
  if (suffix.empty()) {
    return std::nullopt;
  }
  std::size_t index = 0;
  const char* end = suffix.data() + suffix.size();
  const auto [ptr, ec] = std::from_chars(suffix.data(), end, index);
  if (ec != std::errc{} || ptr != end) {
    return std::nullopt;
  }
  return index;
}

// Sheets that Settings links to and that go back to it.
bool returns_to_settings(UiScreen screen) {
  return screen == UiScreen::Mood || screen == UiScreen::SoundSource || screen == UiScreen::About;
}

std::string_view preferred_mood_preset(core::Mood mood) {
  switch (mood) {
  case core::Mood::Calm:
    return "Mashup (13)";
  case core::Mood::Flow:
    return "Fractical dancer";
  case core::Mood::Wild:
    return "maggot filigree";
  }
  return "";
}

bool contains_ci(std::string_view haystack, std::string_view needle) {
  if (needle.empty()) {
    return false;
  }
  return std::search(haystack.begin(), haystack.end(), needle.begin(), needle.end(),
                     [](char a, char b) {
                       return std::tolower(static_cast<unsigned char>(a)) ==
                              std::tolower(static_cast<unsigned char>(b));
                     }) != haystack.end();
}

std::string mood_thumbnail_for(const app::Director& source, core::Mood mood) {
  const std::string_view preferred = preferred_mood_preset(mood);
  const bool skip_flashing = source.skip_flashing();
  std::string fallback;
  for (const core::PresetMetadata* preset :
       source.catalog().eligible_for_tier(core::PresetTier::DesktopOnly)) {
    if (core::mood_of(*preset) != mood) {
      continue;
    }
    if (skip_flashing && core::is_flashing(*preset)) {
      continue;
    }
    if (preset->thumbnail.empty()) {
      continue;
    }
    if (contains_ci(preset->name, preferred)) {
      return preset->thumbnail;
    }
    if (fallback.empty()) {
      fallback = preset->thumbnail;
    }
  }
  return fallback;
}

} // namespace

KeyBinding binding_for(Key key) {
  switch (key) {
  case Key::F:
  case Key::F11:
    return ui_action(UiAction::ToggleFullscreen);
  case Key::H:
    return ui_action(UiAction::ToggleOverlay);
  case Key::Space:
  case Key::Tab:
  case Key::Enter:
    return ui_action(UiAction::ShowOverlay);
  case Key::Right:
  case Key::N:
    return ui_action(UiAction::NextPreset);
  case Key::Left:
  case Key::P:
    return ui_action(UiAction::PrevPreset);
  case Key::L:
    return ui_action(UiAction::ToggleLock);
  case Key::V:
  case Key::Up:
    return ui_action(UiAction::ToggleFavorite);
  case Key::B:
    return ui_action(UiAction::HideVisual);
  case Key::Z:
    return ui_action(UiAction::Undo);
  case Key::D:
  case Key::Down:
    return open_action(UiScreen::Library);
  case Key::M:
    return open_action(UiScreen::Mood);
  case Key::S:
    return open_action(UiScreen::Settings);
  case Key::Escape:
    return {KeyBinding::Kind::Back, UiAction::CloseScreen, {}};
  case Key::Q:
    return {KeyBinding::Kind::Quit, UiAction::CloseScreen, {}};
  }
  return ui_action(UiAction::ShowOverlay);
}

Controller::Controller(bool fullscreen) {
  state_.fullscreen = fullscreen;
  sync();
}

void Controller::bind_director(app::Director* director) {
  if (director != director_) {
    director_ = director;
    forget_visuals();
  }
  // The old Spectrum style kept Spectrum bars on until the user chose something else.
  if (director != nullptr && settings_.open_on_spectrum_bars &&
      director->select_preset(kSpectrumBarsId)) {
    if (!director->is_locked()) {
      director->toggle_lock();
    }
    settings_.open_on_spectrum_bars = false;
  }
  sync();
}

void Controller::set_settings(core::UserSettings settings) {
  settings_ = std::move(settings);
  sync();
}

void Controller::show_first_run_if_needed() {
  if (!settings_.photosensitivity_accepted && state_.screen == UiScreen::None) {
    set_screen(UiScreen::FirstRun);
    sync();
  } else {
    show_start_hint();
  }
}

void Controller::show_start_hint() {
  if (!viewport_.is_tv || state_.screen != UiScreen::None) {
    return;
  }
  state_.start_hint = true;
  start_hint_left_ = kStartHintSeconds;
  sync();
}

void Controller::dismiss_start_hint() {
  if (state_.start_hint) {
    state_.start_hint = false;
    start_hint_left_ = 0.0;
    sync();
  }
}

void Controller::set_no_sound_enabled(bool enabled) {
  no_sound_enabled_ = enabled;
}

void Controller::set_microphone_supported(bool supported) {
  if (supported != state_.microphone_supported) {
    state_.microphone_supported = supported;
    ++revision_;
    sync();
  }
}

void Controller::set_import_supported(bool supported) {
  if (supported != state_.import_supported) {
    state_.import_supported = supported;
    ++revision_;
    sync();
  }
}

void Controller::set_vsync_in_use(bool in_use) {
  state_.vsync = in_use;
  if (in_use != settings_.vsync && state_.focused_id == "settings_vsync") {
    state_.focused_id = "frame_limit_none"; // The switch goes: the next row takes the focus.
  }
  sync();
}

void Controller::set_language(ui::Language language) {
  state_.language = language;
  sync();
}

void Controller::set_app_info(std::shared_ptr<const ui::AppInfo> info) {
  state_.app_info = std::move(info);
  sync();
}

void Controller::set_media_control(ports::IMediaControl* media) {
  media_ = media;
  state_.music_controls = media != nullptr;
  state_.music_playing.reset();
  music_poll_left_ = 0.0;
  sync();
}

void Controller::control_music(ports::MediaCommand command) {
  if (media_ != nullptr) {
    media_->send(command);
    music_poll_left_ = kMusicPollSeconds;
  }
}

// Asks only while the controls can show the answer, and at once when they open.
void Controller::poll_music(double dt_seconds) {
  if (media_ == nullptr || viewport_.is_tv || state_.screen != UiScreen::Controls) {
    music_poll_left_ = 0.0;
    return;
  }
  music_poll_left_ -= dt_seconds;
  if (music_poll_left_ <= 0.0) {
    music_poll_left_ = kMusicPollSeconds;
    state_.music_playing = media_->is_playing();
  }
}

void Controller::set_audio_permission_granted(bool granted) {
  const bool was_awaiting = std::exchange(awaiting_permission_, false);
  state_.audio_permission_missing = !granted;
  if (!granted && was_awaiting && no_sound_enabled_ && !demo_mode_ &&
      !settings_.keep_screen_clean && state_.screen == UiScreen::None) {
    open_no_sound();
  }
  sync();
}

void Controller::set_demo_mode(bool enabled) {
  demo_mode_ = enabled;
  if (enabled) {
    silence_seconds_ = 0.0;
  }
}

HostRequest Controller::exit_demo_mode() {
  if (!demo_mode_) {
    return HostRequest::None;
  }
  demo_mode_ = false;
  silence_seconds_ = 0.0;
  sync();
  return HostRequest::LeaveDemoBeat;
}

HostRequest Controller::handle_key(Key key) {
  dismiss_start_hint();
  const std::optional<ui::DPadKey> direction = arrow(key);
  if (direction && state_.screen == UiScreen::Settings &&
      (direction == ui::DPadKey::Left || direction == ui::DPadKey::Right) &&
      layout().focused_id == "settings_bass_slider") {
    const int delta = direction == ui::DPadKey::Right ? kBassReactionStep : -kBassReactionStep;
    return dispatch(UiAction::SetBassReaction,
                    {.percent = settings_.bass_reaction_percent + delta});
  }
  if (state_.screen == UiScreen::License &&
      (direction == ui::DPadKey::Up || direction == ui::DPadKey::Down)) {
    // Nothing in the text takes the focus: it stays on Close.
    const float page = layout().settings_scroll.content_rect.h * kLicenseKeyScroll;
    scroll_settings(direction == ui::DPadKey::Down ? page : -page);
    return HostRequest::None;
  }
  if (direction && (ui::is_sheet(state_.screen) ||
                    (state_.screen == UiScreen::Controls && input_mode_ == ui::InputMode::DPad))) {
    move_focus(*direction);
    return HostRequest::None;
  }
  if (key == Key::Tab && state_.screen != UiScreen::None) {
    focus_next();
    return HostRequest::None;
  }
  if ((key == Key::Enter || key == Key::Space) &&
      (state_.focus_visible || input_mode_ == ui::InputMode::DPad)) {
    return press(hold_layout()->focused_id);
  }
  if (key == Key::Enter && state_.screen == UiScreen::FirstRun) {
    return press("allow_and_start"); // The one main action, before any Tab.
  }
  const KeyBinding binding = binding_for(key);
  switch (binding.kind) {
  case KeyBinding::Kind::Ui:
    // The key of an open sheet closes it again.
    if (binding.action == UiAction::OpenScreen && binding.args.screen == state_.screen) {
      return dispatch(UiAction::CloseScreen);
    }
    return dispatch(binding.action, binding.args);
  case KeyBinding::Kind::Quit:
    return HostRequest::Quit;
  case KeyBinding::Kind::Back:
    return go_back();
  }
  return HostRequest::None;
}

HostRequest Controller::go_back() {
  if (state_.screen == UiScreen::None || state_.screen == UiScreen::FirstRun) {
    return HostRequest::Quit;
  }
  return dispatch(UiAction::CloseScreen);
}

HostRequest Controller::press(std::string_view widget_id) {
  // The next visual is under the finger at once, and Undo brings back only the last one: a double
  // tap must not hide or restore two.
  const auto pressed_twice = [this](UiMessage message) {
    return message_ == message &&
           message_left_ > ui::message_seconds(message) - kDoublePressSeconds;
  };
  if (widget_id == "hide" && pressed_twice(UiMessage::Hidden)) {
    sync(); // The press took the focus ring away.
    return HostRequest::None;
  }
  if (const std::optional<ui::TvCardRef> card = ui::tv_card_ref(widget_id)) {
    const std::vector<ui::TvRowItems> rows = ui::tv_rows(state_.visuals, state_.library_filter);
    if (const std::optional<std::size_t> index = ui::tv_card_visual(rows, *card)) {
      return dispatch(UiAction::SelectPreset, {.visual_id = state_.visuals[*index].id});
    }
    return dispatch(UiAction::ShowOverlay);
  }
  if (const std::optional<std::size_t> filtered = ui::library_card_index(widget_id)) {
    const std::optional<std::size_t> actual =
        (state_.library_cache != nullptr &&
         state_.library_cache->counts.total() == state_.visuals.size() &&
         state_.library_cache->filter == state_.library_filter &&
         *filtered < state_.library_cache->filtered_indices.size())
            ? std::optional<std::size_t>(state_.library_cache->filtered_indices[*filtered])
            : ui::find_filtered_visual_index(state_.visuals, state_.library_filter, *filtered);
    if (actual && *actual < state_.visuals.size()) {
      if (state_.visuals[*actual].hidden) {
        if (pressed_twice(UiMessage::Restored)) {
          sync();
          return HostRequest::None;
        }
        return dispatch(UiAction::RestoreVisual, {.visual_id = state_.visuals[*actual].id});
      }
      return dispatch(UiAction::SelectPreset, {.visual_id = state_.visuals[*actual].id});
    }
    return dispatch(UiAction::ShowOverlay);
  }
  if (const std::optional<ui::LibraryFilter> filter = ui::library_filter_for_chip(widget_id)) {
    return dispatch(UiAction::SetLibraryFilter, {.filter = *filter});
  }
  if (widget_id == "settings_listening") {
    if (state_.audio_permission_missing) {
      return dispatch(UiAction::AllowAudioAccess);
    }
    return dispatch(UiAction::OpenScreen, {.screen = UiScreen::SoundSource});
  }
  if (const std::optional<std::size_t> device_idx = parse_sound_device_index(widget_id)) {
    std::string device_id;
    if (*device_idx > 0U && *device_idx - 1U < state_.audio_output_devices.size()) {
      device_id = state_.audio_output_devices[*device_idx - 1U].id;
    }
    return dispatch(UiAction::SelectAudioSource, {.output_device = std::move(device_id)});
  }
  if (const std::optional<KeyBinding> action = action_for_widget(widget_id)) {
    return dispatch(action->action, action->args);
  }
  // A panel or label: keep the overlay up.
  return dispatch(UiAction::ShowOverlay);
}

HostRequest Controller::handle_pointer_click(float x, float y) {
  const std::shared_ptr<const ui::LayoutResult> current = hold_layout(); // As it is on screen.
  state_.focus_visible = false;
  // Later widgets draw on top, so search from the back.
  for (auto it = current->widgets.rbegin(); it != current->widgets.rend(); ++it) {
    if (hit_widget(*it, x, y)) {
      if (it->id == "settings_bass_slider") {
        set_bass_slider_at(x);
        return HostRequest::None;
      }
      return press(it->id);
    }
  }
  if (state_.screen == UiScreen::Controls) {
    return dispatch(UiAction::HideOverlay);
  }
  if (ui::is_sheet(state_.screen) && !ui::covers_visual(state_.screen, viewport_)) {
    return dispatch(UiAction::CloseScreen);
  }
  return dispatch(UiAction::ShowOverlay);
}

HostRequest Controller::press_widget(std::string_view widget_id) {
  if (widget_id == "settings_bass_slider") {
    return HostRequest::None;
  }
  state_.focus_visible = false;
  return press(widget_id);
}

void Controller::focus_widget(std::string_view widget_id) {
  auto_hide_.restart();
  const std::shared_ptr<const ui::LayoutResult> held = hold_layout();
  const ui::LayoutResult& current = *held;
  const auto found = std::find_if(
      current.widgets.begin(), current.widgets.end(), [widget_id](const ui::WidgetBox& widget) {
        return widget.visible && widget.focusable && widget.id == widget_id;
      });
  if (found == current.widgets.end() || state_.focused_id == widget_id) {
    return;
  }
  state_.focused_id = std::string(widget_id);
  reveal_library_focus(current.library_scroll);
  reveal_settings_focus(current);
  settle_tv_library();
  sync();
}

void Controller::set_screen_reader_active(bool active) {
  screen_reader_active_ = active;
  auto_hide_.restart();
  if (active) {
    dispatch(UiAction::ShowOverlay);
  }
}

void Controller::handle_pointer_motion(float x, float y) {
  auto_hide_.restart();
  pointer_awake_left_ = kCursorSeconds;
  if (input_mode_ != ui::InputMode::Pointer) {
    return;
  }
  if (!state_.has_content()) {
    hover({}); // What was under the pointer is gone, and may come back elsewhere.
    sync();
    return;
  }
  const ui::LayoutResult& current = layout();
  std::string id;
  for (auto it = current.widgets.rbegin(); it != current.widgets.rend(); ++it) {
    if (hit_widget(*it, x, y)) {
      id = it->focusable ? it->id : std::string();
      break;
    }
  }
  hover(std::move(id));
  sync();
}

void Controller::hover(std::string id) {
  if (id == state_.hovered_id) {
    return;
  }
  state_.hovered_id = std::move(id);
  state_.tooltip = false;
  hover_seconds_ = 0.0;
}

const ui::LayoutResult& Controller::layout() const {
  return *hold_layout();
}

std::shared_ptr<const ui::LayoutResult> Controller::hold_layout() const {
  // Between a change of `state_` and the sync() that reports it, the revision is still the old one.
  const bool synced = same_overlay_content(last_synced_, state_,
                                           last_synced_visuals_revision_ == visuals_revision_);
  if (!synced || layout_revision_ != revision_ || layout_->input_mode != input_mode_ ||
      layout_->viewport != viewport_) {
    layout_ = std::make_shared<const ui::LayoutResult>(
        ui::compute_layout(state_, viewport_, input_mode_));
    layout_revision_ = synced ? std::optional(revision_) : std::nullopt;
  }
  return layout_;
}

bool Controller::scroll_by_wheel(float notches) {
  if (state_.screen == UiScreen::Library) {
    const float stride = layout().library_scroll.row_stride;
    return scroll_library(-notches *
                          (stride > 0.0F ? stride * 0.5F : 120.0F * viewport_.density_scale));
  }
  if (list_scroll_offset() == nullptr) {
    return false;
  }
  const float stride = layout().settings_scroll.item_stride;
  return scroll_settings(-notches * (stride > 0.0F ? stride : 64.0F * viewport_.density_scale));
}

bool Controller::scroll_library(float delta_y) {
  if (state_.screen != UiScreen::Library || !std::isfinite(delta_y) || delta_y == 0.0F) {
    return false;
  }
  const ui::LibraryScrollInfo scroll = layout().library_scroll;
  const float next = std::clamp(scroll.scroll_offset + delta_y, 0.0F, scroll.max_scroll);
  const bool moved = std::abs(next - state_.library_scroll_offset) > 1e-4F;
  state_.library_scroll_offset = next;
  sync();
  return moved;
}

bool Controller::scroll_library_chips(float delta_x) {
  if (state_.screen != UiScreen::Library || !std::isfinite(delta_x) || delta_x == 0.0F) {
    return false;
  }
  const ui::LibraryScrollInfo scroll = layout().library_scroll;
  const float next =
      std::clamp(scroll.chips_scroll_offset + delta_x, 0.0F, scroll.chips_max_scroll);
  const bool moved = std::abs(next - state_.library_chip_scroll_offset) > 1e-4F;
  state_.library_chip_scroll_offset = next;
  sync();
  return moved;
}

float* Controller::list_scroll_offset() {
  switch (state_.screen) {
  case UiScreen::Settings:
    return &state_.settings_scroll_offset;
  case UiScreen::SoundSource:
    return &state_.sound_source_scroll_offset;
  case UiScreen::About:
    return &state_.about_scroll_offset;
  case UiScreen::License:
    return &state_.license_scroll_offset;
  default:
    return nullptr;
  }
}

bool Controller::scroll_settings(float delta_y) {
  float* const offset = list_scroll_offset();
  if (offset == nullptr || !std::isfinite(delta_y) || delta_y == 0.0F) {
    return false;
  }
  const ui::SettingsScrollInfo scroll = layout().settings_scroll;
  const float next = std::clamp(scroll.scroll_offset + delta_y, 0.0F, scroll.max_scroll);
  const bool moved = std::abs(next - *offset) > 1e-4F;
  *offset = next;
  sync();
  return moved;
}

bool Controller::is_point_in_settings(float x, float y) const {
  const ui::SettingsScrollInfo scroll = layout().settings_scroll;
  if (!scroll.open) {
    return false;
  }
  // Rows that all fit are plain buttons: a tap that slips a little must not become a drag.
  return (state_.screen == UiScreen::Settings || scroll.max_scroll > 0.0F) &&
         contains(scroll.panel_rect, x, y);
}

bool Controller::is_point_in_settings_slider(float x, float y) const {
  if (state_.screen != UiScreen::Settings) {
    return false;
  }
  const ui::LayoutResult& current = layout();
  const auto top = std::find_if(current.widgets.rbegin(), current.widgets.rend(),
                                [x, y](const ui::WidgetBox& w) { return hit_widget(w, x, y); });
  return top != current.widgets.rend() && top->id == "settings_bass_slider";
}

bool Controller::set_bass_slider_at(float x) {
  if (state_.screen != UiScreen::Settings) {
    return false;
  }
  const ui::Rect slider = layout().settings_scroll.bass_slider_rect;
  if (slider.w <= 0.0F) {
    return false;
  }
  const float knob_pad = 10.0F * (viewport_.density_scale > 0.0F ? viewport_.density_scale : 1.0F);
  const float track_w = std::max(1.0F, slider.w - 2.0F * knob_pad);
  const float t = std::clamp((x - (slider.x + knob_pad)) / track_w, 0.0F, 1.0F);
  const int steps =
      (core::kMaxBassReactionPercent - core::kMinBassReactionPercent) / kBassReactionStep;
  const int value =
      core::kMinBassReactionPercent +
      static_cast<int>(std::lround(t * static_cast<float>(steps))) * kBassReactionStep;
  const int before = settings_.bass_reaction_percent;
  dispatch(UiAction::SetBassReaction, {.percent = value});
  return settings_.bass_reaction_percent != before;
}

bool Controller::is_point_in_library(float x, float y) const {
  return state_.screen == UiScreen::Library && contains(layout().library_scroll.panel_rect, x, y);
}

bool Controller::is_point_in_library_chips(float x, float y) const {
  return state_.screen == UiScreen::Library && contains(layout().library_scroll.chips_rect, x, y);
}

bool Controller::can_pull_drawer(float x, float y) const {
  const ui::LayoutResult& current = layout();
  if (!contains(current.drawer_rect, x, y)) {
    return false;
  }
  const ui::LibraryScrollInfo& library = current.library_scroll;
  const ui::SettingsScrollInfo& list = current.settings_scroll;
  if (library.open) {
    return y < library.grid_rect.y || library.scroll_offset <= 0.0F;
  }
  return !list.open || y < list.content_rect.y || list.scroll_offset <= 0.0F;
}

void Controller::grab_drawer() {
  if (!ui::is_drawer(state_.screen, viewport_, input_mode_)) {
    return;
  }
  const ui::Surface drawer = ui::panel_surface(state_.screen);
  drawer_pull_ = {.from = static_cast<double>(state_.reveals[drawer]),
                  .distance = static_cast<double>(layout().draw_list.drawers[drawer])};
  pull_drawer(0.0F);
}

void Controller::pull_drawer(float distance) {
  if (!drawer_pull_ || !(drawer_pull_->distance > 0.0) || !std::isfinite(distance)) {
    return;
  }
  const double value = std::clamp(
      drawer_pull_->from - static_cast<double>(distance) / drawer_pull_->distance, 0.0, 1.0);
  motions_[ui::panel_surface(state_.screen)] = {
      .shown = true, .value = value, .from = value, .by_hand = true};
  sync();
}

void Controller::release_drawer(bool close) {
  if (!drawer_pull_) {
    return;
  }
  if (close) {
    dispatch(UiAction::CloseScreen);
  } else {
    let_go_of_drawer();
    sync();
  }
}

// From here on the drawer moves by itself again.
void Controller::let_go_of_drawer() {
  if (!std::exchange(drawer_pull_, std::nullopt)) {
    return;
  }
  Motion& motion = motions_[ui::panel_surface(state_.screen)];
  if (viewport_.reduced_motion) {
    motion.value = motion.from = 1.0;
  } else {
    motion.time = 0.0;
  }
}

bool Controller::is_point_on_visual(float x, float y) const {
  const ui::LayoutResult& current = layout();
  return !ui::covers_visual(state_.screen, viewport_) &&
         std::none_of(current.widgets.begin(), current.widgets.end(),
                      [x, y](const ui::WidgetBox& widget) { return hit_widget(widget, x, y); });
}

void Controller::open_screen(UiScreen screen) {
  if (screen == state_.screen) {
    return;
  }
  if (screen == UiScreen::License) { // Keeps `return_to_`, the way back from About.
    remember_focus();
    set_screen(screen);
    return;
  }
  const bool from_settings = state_.screen == UiScreen::Settings && returns_to_settings(screen);
  return_to_ = from_settings ? UiScreen::Settings : UiScreen::Controls;
  if (!ui::is_sheet(state_.screen) || state_.screen == UiScreen::Settings) {
    remember_focus();
  }
  set_screen(screen);
}

void Controller::remember_focus() {
  const bool shown = input_mode_ == ui::InputMode::DPad || state_.focus_visible;
  focus_stack_.push_back(shown && state_.screen != UiScreen::None ? layout().focused_id
                                                                  : std::string());
}

void Controller::restore_focus() {
  if (focus_stack_.empty()) {
    return;
  }
  std::string id = std::move(focus_stack_.back());
  focus_stack_.pop_back();
  if (!id.empty()) {
    state_.focused_id = std::move(id);
  }
}

void Controller::close_screen() {
  if (state_.screen == UiScreen::FirstRun) {
    finish_first_run(false);
  } else if (ui::is_sheet(state_.screen)) {
    if (state_.screen == UiScreen::NoSound) {
      no_sound_shown_ = true;
    }
    set_screen(state_.screen == UiScreen::License ? UiScreen::About
                                                  : std::exchange(return_to_, UiScreen::Controls));
    restore_focus();
  } else {
    set_screen(UiScreen::None);
  }
}

void Controller::apply_skip_flashing() {
  if (director_ != nullptr) {
    director_->set_skip_flashing(settings_.skip_flashing);
  }
}

void Controller::apply_bass_reaction() {
  if (director_ != nullptr) {
    director_->set_bass_reaction_percent(settings_.bass_reaction_percent);
  }
}

void Controller::finish_first_run(bool demo) {
  settings_.photosensitivity_accepted = true;
  settings_.first_run_done = true;
  if (demo) {
    demo_mode_ = true;
    silence_seconds_ = 0.0;
  }
  apply_skip_flashing();
  set_screen(UiScreen::None);
  if (viewport_.is_tv) {
    show_start_hint();
  } else {
    show_message(UiMessage::FirstRunHint);
  }
}

void Controller::open_no_sound() {
  no_sound_shown_ = true;
  return_to_ = UiScreen::None;
  set_screen(UiScreen::NoSound);
}

void Controller::set_screen(UiScreen screen) {
  if (screen == state_.screen) {
    return;
  }
  let_go_of_drawer();
  const bool returning_to_settings =
      screen == UiScreen::Settings && returns_to_settings(state_.screen);
  const bool returning_to_about = screen == UiScreen::About && state_.screen == UiScreen::License;
  const bool from_drawer = ui::is_drawer(state_.screen, viewport_, input_mode_);
  const bool to_drawer = ui::is_drawer(screen, viewport_, input_mode_);
  const float replaced = to_drawer ? replace_drawers(screen) : 0.0F;
  if (from_drawer && !to_drawer) {
    // Those that still fade on this one would stay behind while it slides down.
    for (std::size_t panel = 0; panel < ui::kUiScreenCount; ++panel) {
      if (panel != ui::panel_surface(state_.screen)) {
        state_.leaving[panel].reset();
        motions_[panel] = {};
      }
    }
  }
  if (!from_drawer || !to_drawer) {
    leave_behind(ui::panel_surface(state_.screen));
  }
  leave_behind(ui::message_surface(state_.screen));
  state_.leaving[ui::panel_surface(screen)].reset();
  if (screen == UiScreen::FirstRun) {
    // The warning about flashing comes before any visual, so nothing may show through it.
    motions_[ui::panel_surface(screen)] = {.shown = true, .value = 1.0, .from = 1.0};
  }
  hover({});
  state_.screen = screen;
  state_.library_scroll_offset = 0.0F;
  state_.library_chip_scroll_offset = 0.0F;
  state_.sound_source_scroll_offset = 0.0F;
  state_.license_scroll_offset = 0.0F;
  if (!returning_to_about && screen == UiScreen::About) {
    state_.about_scroll_offset = 0.0F;
  }
  if (!returning_to_settings && screen == UiScreen::Settings) {
    state_.settings_scroll_offset = 0.0F;
  }
  state_.tv_row_columns = {};
  state_.tv_row_scroll = {};
  state_.focused_id.clear();
  if (screen != UiScreen::None) {
    dismiss_start_hint();
  } else {
    focus_stack_.clear();
  }
  state_.focus_visible = state_.focus_visible && screen != UiScreen::None;
  if (screen == UiScreen::Library) {
    state_.library_filter = ui::LibraryFilter::All;
    project_playback();
    refresh_visuals();
    open_library_filter();
    scroll_library_to_current();
    reveal_library_chip(state_.library_filter);
    settle_tv_library();
  }
  if (ui::is_sheet(screen)) {
    clear_message();
  }
  if (replaced > 0.0F) {
    // From the same upper edge up to its own, or at once where it is lower.
    const ui::Surface panel = ui::panel_surface(screen);
    const float distance = layout().draw_list.drawers[panel];
    const double value =
        distance > replaced ? static_cast<double>(replaced) / static_cast<double>(distance) : 1.0;
    motions_[panel] = {
        .shown = true, .value = value, .from = value, .time = value < 1.0 ? 0.0 : 1.0};
  }
}

void Controller::show_message(UiMessage message) {
  if (message == UiMessage::Liked) {
    heart_left_ = kHeartSeconds;
  }
  if (ui::offers_undo(message_) && !ui::offers_undo(message)) {
    return; // Only another Undo takes Undo away before its time is up.
  }
  custom_message_.clear();
  message_ = message;
  message_left_ = ui::message_seconds(message);
}

void Controller::clear_message() {
  message_ = UiMessage::None;
  custom_message_.clear();
  message_left_ = 0.0;
  heart_left_ = 0.0;
  if (state_.focused_id == "undo") {
    state_.focused_id.clear();
    if (state_.screen == UiScreen::Settings) {
      // The row it came from, or the next one once that has nothing left to restore.
      state_.focused_id =
          state_.hidden_count > 0U ? "settings_restore_hidden" : "settings_performance";
      reveal_settings_focus(layout());
    }
  }
}

void Controller::show_status_message(std::string text) {
  if (text.empty()) {
    return;
  }
  if (ui::offers_undo(message_)) {
    pending_status_ = std::move(text); // sync() shows it after the Undo.
    return;
  }
  set_status_message(std::move(text));
  sync();
}

void Controller::show_status_message(const ui::Phrase& text) {
  show_status_message(std::string(text.in(state_.language)));
}

void Controller::set_status_message(std::string text) {
  custom_message_ = std::move(text);
  ++message_serial_;
  message_ = UiMessage::Custom;
  message_left_ = ui::message_seconds(UiMessage::Custom);
}

void Controller::hide_visual() {
  const core::PresetMetadata* current =
      director_ != nullptr ? director_->current_preset() : nullptr;
  if (current == nullptr || current->banned) {
    return; // Hidden already, it only plays because nothing else is left.
  }
  undo_id_ = current->id;
  const std::string name = title_of(*current);
  director_->ban_current();
  if (ui::is_sheet(state_.screen)) {
    set_screen(UiScreen::Controls);
    restore_focus();
  }
  show_message(UiMessage::Hidden);
  custom_message_ = ui::words::kHiddenMessage.in(state_.language, {name});
  ++message_serial_; // Hiding the next visual is news although the message stays the same kind.
  focus_undo();
}

void Controller::restore_hidden() {
  if (director_ == nullptr) {
    return;
  }
  std::vector<std::string> hidden;
  for (const core::PresetMetadata& preset : director_->catalog().presets()) {
    if (preset.banned) {
      hidden.push_back(preset.id);
    }
  }
  if (hidden.empty()) {
    return; // Keeps the Undo of the last time.
  }
  restored_ids_ = std::move(hidden);
  director_->unhide_all();
  show_message(UiMessage::Restored);
  custom_message_ = ui::words::kRestoredCount.in(state_.language, restored_ids_.size());
  ++message_serial_; // News, also right after a single visual was restored.
  if (state_.focus_visible) {
    state_.focused_id = "undo"; // The button a keyboard just pressed is gone.
  }
  focus_undo();
}

void Controller::restore_visual(const std::string& id) {
  const core::PresetMetadata* const preset =
      director_ != nullptr ? director_->catalog().find(id) : nullptr;
  if (preset == nullptr || !preset->banned) {
    return;
  }
  restored_ids_ = {preset->id};
  director_->unhide(preset->id);
  show_message(UiMessage::Restored);
  custom_message_ = ui::words::kRestoredMessage.in(state_.language, {title_of(*preset)});
  ++message_serial_;
  if (state_.screen == UiScreen::Library) {
    // The focus stays where it is, on the next hidden visual, or on the last one.
    refresh_visuals();
    const std::size_t left = state_.library_cache->counts.count_for(state_.library_filter);
    if (const std::optional<std::size_t> card = ui::library_card_index(state_.focused_id);
        card && *card >= left) {
      state_.focused_id = left > 0U ? ui::library_card_id(left - 1U) : std::string();
      reveal_library_focus(layout().library_scroll);
    }
  }
  focus_undo();
}

// A remote gets to a new Undo at once.
void Controller::focus_undo() {
  if (input_mode_ == ui::InputMode::DPad) {
    state_.focused_id = "undo";
  }
}

void Controller::scroll_library_to_current() {
  if (state_.screen != UiScreen::Library) {
    return;
  }
  const std::optional<std::size_t> pos =
      ui::find_filtered_position(state_.visuals, state_.library_filter, state_.visual_id);
  if (!pos.has_value()) {
    state_.library_scroll_offset = 0.0F;
    return;
  }
  const ui::LibraryScrollInfo scroll = layout().library_scroll;
  if (scroll.max_scroll <= 0.0F || scroll.row_stride <= 0.0F) {
    state_.library_scroll_offset = 0.0F;
    return;
  }
  // As close to the middle as a whole row at the top allows. The playing row still fits below the
  // rows above it, because they take at most the room that is left beside it.
  const std::size_t row = *pos / scroll.columns;
  const float spare_rows =
      std::max(0.0F, scroll.grid_rect.h - scroll.row_height) / scroll.row_stride;
  const std::size_t above = std::min(row, static_cast<std::size_t>(std::lround(spare_rows * 0.5F)));
  state_.library_scroll_offset =
      std::min(static_cast<float>(row - above) * scroll.row_stride, scroll.max_scroll);
}

// The Library opens on the chip of the pool that is playing. A pool whose list is empty (no
// visual of that mood, nothing liked) opens on All, and so does the TV, whose rows have no chips.
void Controller::open_library_filter() {
  ui::LibraryFilter filter = ui::LibraryFilter::All;
  if (!tv_library() && state_.library_cache != nullptr) {
    const ui::LibraryFilter wanted = ui::library_filter_for_pool(state_.pool);
    if (state_.library_cache->counts.count_for(wanted) > 0U) {
      filter = wanted;
    }
  }
  state_.library_filter = filter;
  if (state_.library_cache == nullptr || state_.library_cache->filter != filter) {
    const std::optional<ui::LibraryCounts> known_counts =
        state_.library_cache != nullptr ? std::optional(state_.library_cache->counts)
                                        : std::nullopt;
    rebuild_library_cache(known_counts);
  }
}

void Controller::reveal_library_chip(ui::LibraryFilter filter) {
  if (state_.screen != UiScreen::Library) {
    return;
  }
  const std::string target_id = ui::library_chip_id(filter);
  const ui::LayoutResult& current = layout();
  const ui::LibraryScrollInfo& scroll = current.library_scroll;
  if (scroll.chips_max_scroll <= 0.0F) {
    state_.library_chip_scroll_offset = 0.0F;
    return;
  }
  for (const ui::WidgetBox& w : current.widgets) {
    if (w.id != target_id) {
      continue;
    }
    // The next chip shows beside it, to show that the strip goes on.
    const float peek = std::clamp((scroll.chips_rect.w - w.rect.w) * 0.5F, 0.0F,
                                  kChipPeekDp * viewport_.density_scale);
    const float left = scroll.chips_rect.x + peek;
    const float right = scroll.chips_rect.x + scroll.chips_rect.w - peek;
    float next = scroll.chips_scroll_offset;
    if (w.rect.x < left) {
      next -= left - w.rect.x;
    } else if (w.rect.x + w.rect.w > right) {
      next += w.rect.x + w.rect.w - right;
    }
    state_.library_chip_scroll_offset = std::clamp(next, 0.0F, scroll.chips_max_scroll);
    break;
  }
}

void Controller::reveal_library_focus(const ui::LibraryScrollInfo& scroll) {
  if (const std::optional<std::size_t> target = ui::library_card_index(state_.focused_id)) {
    const float top = static_cast<float>(*target / scroll.columns) * scroll.row_stride;
    const float min_offset = std::max(top + scroll.row_height - scroll.grid_rect.h, 0.0F);
    state_.library_scroll_offset = std::clamp(scroll.scroll_offset, std::min(min_offset, top),
                                              std::min(top, scroll.max_scroll));
  } else if (const std::optional<ui::LibraryFilter> chip =
                 ui::library_filter_for_chip(state_.focused_id)) {
    reveal_library_chip(*chip);
  }
}

void Controller::reveal_settings_focus(const ui::LayoutResult& current) {
  float* const offset = list_scroll_offset();
  if (offset == nullptr) {
    return;
  }
  const ui::SettingsScrollInfo& scroll = current.settings_scroll;
  if (scroll.max_scroll <= 0.0F) {
    *offset = 0.0F;
    return;
  }
  if (state_.screen == UiScreen::About && state_.focused_id == "close") {
    *offset = 0.0F; // The name and version above the first row, which no focus reaches.
    return;
  }
  for (const ui::WidgetBox& w : current.widgets) {
    if (w.id != state_.focused_id || !w.clip_rect.has_value()) {
      continue;
    }
    // With room for the focus outline.
    const float view_top = scroll.content_rect.y + current.focus_outset_px;
    const float view_bottom =
        scroll.content_rect.y + scroll.content_rect.h - current.focus_outset_px;
    float next = scroll.scroll_offset;
    if (w.rect.y < view_top) {
      next -= view_top - w.rect.y;
    } else if (w.rect.y + w.rect.h > view_bottom) {
      next += w.rect.y + w.rect.h - view_bottom;
    }
    *offset = std::clamp(next, 0.0F, scroll.max_scroll);
    break;
  }
}

void Controller::rebuild_library_cache(std::optional<ui::LibraryCounts> known_counts) {
  state_.library_cache =
      ui::build_library_cache(state_.visuals, state_.library_filter, known_counts);
}

void Controller::move_focus(ui::DPadKey direction) {
  auto_hide_.restart();
  const std::shared_ptr<const ui::LayoutResult> held = hold_layout();
  const ui::LayoutResult& current = *held;
  const std::optional<std::size_t> card = ui::library_card_index(current.focused_id);
  const std::size_t count = current.library_scroll.filtered_count;
  const std::size_t columns = current.library_scroll.columns;
  if (!current.focus_visible) {
    state_.focus_visible = true;
    state_.focused_id = current.focused_id;
  } else if (tv_library()) {
    const ui::DPadKey keys[1]{direction};
    state_.focused_id = ui::apply_dpad_sequence(current, current.focused_id, keys);
  } else if (card && direction == ui::DPadKey::Down && *card + columns < count) {
    state_.focused_id = ui::library_card_id(*card + columns);
  } else if (card && direction == ui::DPadKey::Down && *card / columns < (count - 1U) / columns) {
    state_.focused_id = ui::library_card_id(count - 1U); // The last row is shorter.
  } else if (card && direction == ui::DPadKey::Up && *card >= columns) {
    state_.focused_id = ui::library_card_id(*card - columns);
  } else {
    const ui::DPadKey keys[1]{direction};
    state_.focused_id = ui::apply_dpad_sequence(current, current.focused_id, keys);
  }
  reveal_library_focus(current.library_scroll);
  reveal_settings_focus(current);
  settle_tv_library();
  sync();
}

// The rows remember where the focus was and keep it in view, so the next layout starts from there.
void Controller::settle_tv_library() {
  if (!tv_library()) {
    return;
  }
  const ui::LayoutResult& current = layout();
  if (const std::optional<ui::TvCardRef> card = ui::tv_card_ref(current.focused_id)) {
    state_.tv_row_columns[static_cast<std::size_t>(card->row)] = card->column;
  }
  const ui::LayoutResult& settled = layout();
  for (std::size_t row = 0; row < ui::kTvRowCount; ++row) {
    if (settled.library_scroll.tv_row_present[row]) {
      state_.tv_row_scroll[row] = settled.library_scroll.tv_row_scroll[row];
    }
  }
}

void Controller::focus_next() {
  auto_hide_.restart();
  const std::shared_ptr<const ui::LayoutResult> held = hold_layout();
  const ui::LayoutResult& current = *held;
  std::vector<std::string_view> ids;
  for (const ui::WidgetBox& widget : current.widgets) {
    if (widget.visible && widget.focusable) {
      ids.push_back(widget.id);
    }
  }
  if (ids.empty()) {
    return;
  }
  auto it = std::find(ids.begin(), ids.end(), current.focused_id);
  if (current.focus_visible && it != ids.end()) {
    ++it;
  }
  state_.focused_id = it != ids.end() ? *it : ids.front();
  state_.focus_visible = true;
  reveal_library_focus(current.library_scroll);
  reveal_settings_focus(current);
  settle_tv_library();
  sync();
}

HostRequest Controller::dispatch(UiAction action, const ui::UiActionArgs& args) {
  if (state_.screen == UiScreen::FirstRun && action != UiAction::CloseScreen &&
      action != UiAction::ToggleFullscreen && action != UiAction::ToggleSkipFlashing &&
      action != UiAction::AcceptFirstRun && action != UiAction::StartDemoBeat) {
    sync(); // The press that got here took the focus ring away.
    return HostRequest::None;
  }
  HostRequest request = HostRequest::None;
  switch (action) {
  case UiAction::ToggleOverlay:
    set_screen(state_.screen == UiScreen::None ? UiScreen::Controls : UiScreen::None);
    break;
  case UiAction::HideOverlay:
    set_screen(UiScreen::None);
    break;
  case UiAction::ShowOverlay:
    if (state_.screen == UiScreen::None) {
      set_screen(UiScreen::Controls);
    }
    break;
  case UiAction::OpenScreen:
    if (args.screen == UiScreen::License) {
      if (state_.screen != UiScreen::About || state_.app_info == nullptr ||
          args.license >= state_.app_info->licenses.size() ||
          state_.app_info->licenses[args.license].text == nullptr) {
        break;
      }
      state_.license = args.license;
    }
    open_screen(args.screen);
    break;
  case UiAction::CloseScreen:
    close_screen();
    break;
  case UiAction::ToggleFullscreen:
    state_.fullscreen = !state_.fullscreen;
    request = HostRequest::ApplyFullscreen;
    break;
  case UiAction::NextPreset:
  case UiAction::PrevPreset:
    if (director_ != nullptr) {
      action == UiAction::NextPreset ? director_->next_preset() : director_->previous_preset();
    }
    break;
  case UiAction::SelectPreset:
    if (director_ != nullptr && director_->select_preset(args.visual_id)) {
      set_screen(UiScreen::Controls);
      restore_focus();
    }
    break;
  case UiAction::ToggleLock:
    if (director_ != nullptr) {
      director_->toggle_lock();
    }
    break;
  case UiAction::ToggleFavorite:
  case UiAction::LikeOnly: {
    const core::PresetMetadata* current =
        director_ != nullptr ? director_->current_preset() : nullptr;
    if (current != nullptr &&
        (action == UiAction::ToggleFavorite || !current->favorite || current->banned)) {
      if (action == UiAction::ToggleFavorite || !current->favorite) {
        director_->toggle_favorite();
      }
      if (current->favorite) {
        director_->unhide(current->id); // Only a last resort can be hidden and still play.
      }
      show_message(current->favorite ? UiMessage::Liked : UiMessage::Unliked);
    }
    break;
  }
  case UiAction::HideVisual:
    hide_visual();
    break;
  case UiAction::Undo:
    if (message_ == UiMessage::Hidden) {
      clear_message();
      if (director_ != nullptr) {
        director_->unhide(undo_id_);
        director_->select_preset(undo_id_);
      }
    } else if (message_ == UiMessage::Restored) {
      if (director_ != nullptr) {
        director_->hide(restored_ids_);
        project_playback(); // The focus goes back to the Hidden visuals row, which needs its
                            // button.
      }
      clear_message();
    }
    break;
  case UiAction::RestoreVisual:
    restore_visual(args.visual_id);
    break;
  case UiAction::UnhideAll:
    restore_hidden();
    break;
  case UiAction::ImportVisuals:
    if (state_.import_supported) {
      request = HostRequest::ImportVisuals;
    }
    break;
  case UiAction::ExportLiked:
    if (director_ != nullptr && director_->exportable_count() > 0U) {
      request = HostRequest::ExportLiked;
    }
    break;
  case UiAction::SetPool:
    if (director_ == nullptr) {
      break;
    }
    if (director_->set_pool(args.pool)) {
      settings_.pool = args.pool;
      if (message_ == UiMessage::LikedPoolEmpty || message_ == UiMessage::MoodPoolEmpty) {
        clear_message();
      }
    } else {
      show_message(args.pool == core::PlaybackPool::Liked ? UiMessage::LikedPoolEmpty
                                                          : UiMessage::MoodPoolEmpty);
    }
    break;
  case UiAction::SetPace:
    settings_.auto_advance_seconds =
        std::clamp(args.seconds, core::kMinAutoAdvanceSeconds, core::kMaxAutoAdvanceSeconds);
    if (director_ != nullptr) {
      director_->set_auto_advance_seconds(settings_.auto_advance_seconds);
    }
    break;
  case UiAction::SetBassReaction:
    settings_.bass_reaction_percent = clamp_bass_reaction(args.percent);
    apply_bass_reaction();
    break;
  case UiAction::SetLibraryFilter:
    if (state_.library_filter != args.filter) {
      state_.library_filter = args.filter;
      const std::optional<ui::LibraryCounts> known_counts =
          state_.library_cache != nullptr ? std::optional(state_.library_cache->counts)
                                          : std::nullopt;
      rebuild_library_cache(known_counts);
    }
    state_.library_scroll_offset = 0.0F;
    reveal_library_chip(args.filter);
    break;
  case UiAction::ToggleSkipFlashing:
    settings_.skip_flashing = !settings_.skip_flashing;
    apply_skip_flashing();
    break;
  case UiAction::ToggleKeepScreenClean:
    settings_.keep_screen_clean = !settings_.keep_screen_clean;
    break;
  case UiAction::ToggleShowPerformance:
    settings_.show_performance = !settings_.show_performance;
    break;
  case UiAction::ToggleVsync:
    if (!state_.vsync || state_.vsync_refused) {
      break;
    }
    settings_.vsync = !settings_.vsync;
    state_.vsync = settings_.vsync; // Until the host reports what the driver made of it.
    break;
  case UiAction::SetFrameLimit:
    settings_.frame_limit_fps = args.fps;
    settings_ = core::validated(std::move(settings_));
    if (director_ != nullptr) {
      director_->set_frame_limit_fps(settings_.frame_limit_fps);
    }
    break;
  case UiAction::SelectAudioSource:
    demo_mode_ = false;
    silence_seconds_ = 0.0;
    settings_.output_device = args.output_device;
    request = HostRequest::UseDevice;
    break;
  case UiAction::AcceptFirstRun:
    finish_first_run(false);
    if (input_mode_ != ui::InputMode::Pointer) {
      awaiting_permission_ = true;
      request = HostRequest::RequestAudioPermission;
    }
    break;
  case UiAction::StartDemoBeat:
    if (state_.screen == UiScreen::FirstRun) {
      finish_first_run(true);
    } else {
      demo_mode_ = true;
      silence_seconds_ = 0.0;
    }
    request = HostRequest::StartDemoBeat;
    break;
  case UiAction::AllowAudioAccess:
    awaiting_permission_ = true;
    request = HostRequest::AllowAudioAccess;
    break;
  case UiAction::UseMicrophone:
    demo_mode_ = false;
    no_sound_shown_ = true;
    silence_seconds_ = 0.0;
    if (state_.screen == UiScreen::NoSound) {
      set_screen(UiScreen::None);
    }
    request = HostRequest::UseMicrophone;
    break;
  case UiAction::DismissNoSound:
    no_sound_shown_ = true;
    if (state_.screen == UiScreen::NoSound) {
      set_screen(UiScreen::None);
    }
    break;
  case UiAction::PreviousSong:
    control_music(ports::MediaCommand::Previous);
    break;
  case UiAction::PlayPauseMusic:
    control_music(ports::MediaCommand::PlayPause);
    break;
  case UiAction::NextSong:
    control_music(ports::MediaCommand::Next);
    break;
  case UiAction::OpenSourceCode:
    request = HostRequest::OpenSourceCode;
    break;
  case UiAction::OpenPrivacyPolicy:
    request = HostRequest::OpenPrivacyPolicy;
    break;
  }
  auto_hide_.restart();
  sync();
  return request;
}

void Controller::leave_behind(ui::Surface surface) {
  if (viewport_.reduced_motion || surface == ui::kStill || motions_[surface].value <= 0.0) {
    return;
  }
  std::vector<ui::DrawCmd> commands = layout().draw_list.commands;
  std::erase_if(commands, [surface](const ui::DrawCmd& command) {
    return ui::surface_of(command) != surface;
  });
  if (!commands.empty()) {
    state_.leaving[surface] = std::make_shared<const std::vector<ui::DrawCmd>>(std::move(commands));
  }
}

float Controller::replace_drawers(UiScreen next) {
  if (viewport_.reduced_motion) {
    return 0.0F;
  }
  const ui::DrawList& list = layout().draw_list;
  float shown = 0.0F;
  for (std::size_t i = 0; i < ui::kUiScreenCount; ++i) {
    const auto panel = static_cast<ui::Surface>(i);
    if (list.drawers[panel] <= 0.0F || panel == ui::panel_surface(next)) {
      continue;
    }
    const float offset = ui::reveal_of(panel, state_.reveals, list).offset;
    shown = std::max(shown, list.drawers[panel] - offset);
    std::vector<ui::DrawCmd> commands;
    for (const ui::DrawCmd& command : list.commands) {
      if (ui::surface_of(command) == panel) {
        commands.push_back(ui::apply_reveal(command, {.opacity = 1.0F, .offset = offset}));
      }
    }
    state_.leaving[panel] = std::make_shared<const std::vector<ui::DrawCmd>>(std::move(commands));
    motions_[panel] = {.shown = true, .value = 1.0, .from = 1.0};
  }
  return shown;
}

// What is leaving was drawn for another viewport: everything is at its end at once.
void Controller::drop_motion() {
  drawer_pull_.reset();
  state_.leaving = {};
  for (Motion& motion : motions_) {
    motion.value = motion.from = motion.shown ? 1.0 : 0.0;
    motion.time = 1.0;
  }
}

// Eases every surface out to its place, or out of sight, always from where it is now.
void Controller::advance_motion(double dt_seconds) {
  const double step = viewport_.reduced_motion ? 1.0 : dt_seconds / kMotionSeconds;
  const std::size_t panel = ui::panel_surface(state_.screen);
  const std::size_t message = ui::message_surface(state_.screen);
  for (std::size_t surface = 0; surface < motions_.size(); ++surface) {
    Motion& motion = motions_[surface];
    const bool shown = surface == message ? state_.message != UiMessage::None : surface == panel;
    if (shown != motion.shown) {
      motion = {.shown = shown, .value = motion.value, .from = motion.value, .time = 0.0};
    }
    if (motion.time < 1.0) {
      motion.time = std::min(motion.time + step, 1.0);
      const double left = 1.0 - motion.time;
      const double target = shown ? 1.0 : 0.0;
      motion.value = target + (motion.from - target) * left * left * left;
    }
    if (!shown && motion.time >= 1.0) {
      state_.leaving[surface].reset();
    }
  }
}

void Controller::tick(double dt_seconds) {
  const double dt = dt_seconds > 0.0 ? dt_seconds : 0.0; // Also for NaN.
  if (state_.screen != UiScreen::None &&
      auto_hide_.tick(dt, ui::is_sheet(state_.screen) || ui::offers_undo(message_) ||
                              screen_reader_active_)) {
    set_screen(UiScreen::None);
    sync(); // The bare visual may not show the message, which must not start to come in then.
  }
  poll_music(dt);
  advance_motion(dt);
  if (state_.start_hint) {
    start_hint_left_ -= dt;
    if (start_hint_left_ <= 0.0) {
      dismiss_start_hint();
    }
  }
  if (!state_.hovered_id.empty()) {
    hover_seconds_ += dt;
    state_.tooltip = hover_seconds_ >= kTooltipSeconds;
  }
  heart_left_ = std::max(heart_left_ - dt, 0.0);
  pointer_awake_left_ = std::max(pointer_awake_left_ - dt, 0.0);
  message_left_ -= dt;
  if (message_ != UiMessage::None && message_left_ <= 0.0) {
    const double heart_left = heart_left_;
    clear_message();
    heart_left_ = heart_left;
  }
  const bool has_sound =
      director_ != nullptr && director_->latest_spectrum().rms >= kSilenceRmsThreshold;
  if (has_sound) {
    silence_seconds_ = 0.0;
    if (state_.screen == UiScreen::NoSound) {
      set_screen(UiScreen::None);
    }
  } else if (no_sound_enabled_ && !no_sound_shown_ && !demo_mode_ && !settings_.keep_screen_clean &&
             state_.screen == UiScreen::None) {
    silence_seconds_ += dt;
    if (silence_seconds_ >= kNoSoundTimeoutSeconds) {
      open_no_sound();
    }
  }
  sync();
}

void Controller::set_viewport(const ui::Viewport& viewport) {
  const bool changed = viewport.width != viewport_.width || viewport.height != viewport_.height ||
                       viewport.density_scale != viewport_.density_scale ||
                       viewport.text_scale != viewport_.text_scale ||
                       viewport.insets != viewport_.insets || viewport.is_tv != viewport_.is_tv;
  const bool still = changed || viewport.reduced_motion != viewport_.reduced_motion;
  // Lines break elsewhere in another width: a license stays at the same words.
  const ui::LongText* const license =
      changed && state_.screen == UiScreen::License && state_.app_info != nullptr
          ? state_.app_info->licenses[state_.license].text.get()
          : nullptr;
  ui::LongText::Place place;
  if (license != nullptr) {
    const ui::SettingsScrollInfo scroll = layout().settings_scroll;
    place = license->place_of(
        static_cast<std::size_t>(scroll.scroll_offset / std::max(scroll.line_height, 1.0F)));
  }
  // The library stays at the same visuals, although a row holds more or fewer of them.
  const bool library = changed && state_.screen == UiScreen::Library;
  const ui::LibraryScrollInfo before = library ? layout().library_scroll : ui::LibraryScrollInfo{};
  viewport_ = viewport;
  if (library && before.row_stride > 0.0F) {
    const ui::LibraryScrollInfo after = layout().library_scroll;
    const float visuals =
        before.scroll_offset / before.row_stride * static_cast<float>(before.columns);
    state_.library_scroll_offset = visuals / static_cast<float>(after.columns) * after.row_stride;
  }
  if (license != nullptr) {
    const float line = layout().settings_scroll.line_height;
    state_.license_scroll_offset = static_cast<float>(license->line_at(place)) * line;
  }
  if (still) {
    drop_motion();
    ++revision_;
  }
  auto_hide_.set_timeout(viewport.is_tv ? ui::OverlayAutoHide::kTvTimeoutSeconds
                                        : ui::OverlayAutoHide::kTimeoutSeconds);
  if (library) {
    const ui::LibraryScrollInfo scroll = layout().library_scroll;
    state_.library_scroll_offset = scroll.scroll_offset;
    state_.library_chip_scroll_offset = scroll.chips_scroll_offset;
    sync();
  } else if (float* const offset = list_scroll_offset(); changed && offset != nullptr) {
    const ui::LayoutResult& current = layout();
    *offset = current.settings_scroll.scroll_offset;
    if (current.focus_visible) {
      state_.focused_id = current.focused_id;
      reveal_settings_focus(current);
    }
    sync();
  } else if (still) {
    sync(); // Hosts may draw before the next tick.
  }
}

void Controller::set_input_mode(ui::InputMode mode) {
  if (mode != input_mode_) {
    input_mode_ = mode;
    ++revision_;
  }
}

void Controller::set_fullscreen(bool fullscreen) {
  state_.fullscreen = fullscreen;
  sync();
}

void Controller::set_audio_label(std::string label) {
  state_.audio_source_label = std::move(label);
  sync();
}

void Controller::set_audio_banner(std::string banner) {
  state_.audio_status_banner = std::move(banner);
  sync();
}

void Controller::set_audio_output_devices(std::vector<ui::AudioDeviceOption> devices) {
  state_.audio_output_devices = std::move(devices);
  if (state_.screen == UiScreen::SoundSource) {
    // A shorter list may end above the old offset, or drop the row that had the focus.
    const ui::LayoutResult& current = layout();
    state_.sound_source_scroll_offset = current.settings_scroll.scroll_offset;
    if (current.focus_visible) {
      state_.focused_id = current.focused_id;
      reveal_settings_focus(current);
    }
  }
  sync();
}

void Controller::set_frame_stats(float fps, float internal_scale) {
  // Kept at the precision the performance readout prints ("120 fps, scale 1.00"), so jitter below
  // it never bumps the revision and re-rasterizes an overlay that would look the same.
  state_.fps = std::round(fps);
  state_.internal_scale = std::round(internal_scale * 100.0F) / 100.0F;
  sync();
}

// The listed director changed: its ids mean nothing to the next one.
void Controller::forget_visuals() {
  const bool had_visuals = !state_.visuals.empty() || state_.library_cache != nullptr;
  state_.visuals.clear();
  state_.library_cache.reset();
  state_.mood_thumbnails = {};
  state_.library_scroll_offset = 0.0F;
  state_.library_chip_scroll_offset = 0.0F;
  visuals_catalog_ = nullptr;
  visuals_catalog_revision_ = 0;
  visuals_dirty_ = true;
  if (had_visuals) {
    ++visuals_revision_;
  }
  if (ui::offers_undo(message_)) {
    clear_message();
  }
}

void Controller::refresh_visuals() {
  // All playable visuals and the hidden ones in stable catalog order, so switching between them
  // never reorders rows or resets the user's scroll position.
  const app::Director* const source = director_;
  if (source == nullptr) {
    return;
  }
  const core::PresetCatalog& catalog = source->catalog();
  if (!visuals_dirty_ && visuals_catalog_ == &catalog &&
      visuals_catalog_revision_ == catalog.revision()) {
    return;
  }
  visuals_catalog_ = &catalog;
  visuals_catalog_revision_ = catalog.revision();
  visuals_dirty_ = false;
  state_.visuals.clear();
  for (const core::PresetMetadata& preset : catalog.presets()) {
    // Every hidden one, as Director::hidden_count() counts them and Restore all restores them.
    if (!preset.banned && !core::is_eligible(preset, core::PresetTier::DesktopOnly)) {
      continue;
    }
    state_.visuals.push_back({.id = preset.id,
                              .title = title_of(preset),
                              .author = preset.author,
                              .mood = core::mood_of(preset),
                              .liked = preset.favorite,
                              .flashing = core::is_flashing(preset),
                              .hidden = preset.banned,
                              .thumbnail = preset.thumbnail});
  }
  ++visuals_revision_;
  rebuild_library_cache();
  if (state_.library_scroll_offset > 0.0F || state_.library_chip_scroll_offset > 0.0F) {
    const ui::LibraryScrollInfo scroll = layout().library_scroll;
    state_.library_scroll_offset = scroll.scroll_offset;
    state_.library_chip_scroll_offset = scroll.chips_scroll_offset;
  }
}

void Controller::project_playback() {
  const core::PresetMetadata* current = nullptr;
  state_.locked = false;
  state_.seconds_left.reset();
  state_.ring_progress = 0.0F;
  if (director_ != nullptr) {
    current = director_->current_preset();
    state_.locked = director_->is_locked();
    if (const std::optional<double> left = director_->seconds_until_next()) {
      state_.seconds_left = ui::countdown_seconds(*left);
      state_.ring_progress = static_cast<float>(1.0 - *left / director_->auto_advance_seconds());
    }
  }
  if (current != nullptr) {
    state_.visual_id = current->id;
    state_.title = title_of(*current);
    state_.author = current->author;
    state_.liked = current->favorite;
  } else {
    state_.visual_id.clear();
    state_.title.clear();
    state_.author.clear();
    state_.liked = false;
  }
  state_.can_hide = current != nullptr && !current->banned;
  if (const app::Director* const source = director_) {
    state_.pool = source->pool();
    state_.hidden_count = source->hidden_count();
    state_.liked_count = source->liked_count();
    state_.exportable_count = source->exportable_count();
    if (state_.screen == UiScreen::Mood) {
      state_.mood_thumbnails = {
          mood_thumbnail_for(*source, core::Mood::Calm),
          mood_thumbnail_for(*source, core::Mood::Flow),
          mood_thumbnail_for(*source, core::Mood::Wild),
      };
    }
  } else {
    state_.pool = settings_.pool;
    state_.hidden_count = 0;
    state_.liked_count = 0;
    state_.exportable_count = 0;
    state_.mood_thumbnails = {};
  }
  state_.interval_seconds = settings_.auto_advance_seconds;
}

void Controller::sync() {
  if (message_ == UiMessage::None && !pending_status_.empty()) {
    set_status_message(std::exchange(pending_status_, {}));
  }
  state_.show_performance = settings_.show_performance;
  state_.skip_flashing = settings_.skip_flashing;
  state_.keep_screen_clean = settings_.keep_screen_clean;
  state_.bass_reaction_percent = settings_.bass_reaction_percent;
  state_.vsync_refused = state_.vsync && *state_.vsync != settings_.vsync;
  state_.frame_limit_fps = settings_.frame_limit_fps;
  state_.demo_mode = demo_mode_;
  state_.output_device = settings_.output_device;
  const bool keep_clean = settings_.keep_screen_clean && state_.screen == UiScreen::None;
  const UiMessage message = keep_clean && !ui::offers_undo(message_) ? UiMessage::None : message_;
  const ui::Surface message_surface = ui::message_surface(state_.screen);
  if (message != UiMessage::None) {
    state_.leaving[message_surface].reset();
  } else if (state_.message != UiMessage::None) {
    leave_behind(message_surface);
  }
  state_.message = message;
  state_.custom_message = state_.message == message_ ? custom_message_ : std::string{};
  state_.heart = !keep_clean && heart_left_ > 0.0;
  for (std::size_t surface = 0; surface < motions_.size(); ++surface) {
    // Never quite 0 while open, so the first frame already draws something.
    const bool shown = surface == ui::panel_surface(state_.screen) ||
                       (surface == message_surface && message != UiMessage::None);
    const double value = motions_[surface].value;
    state_.reveals[surface] =
        static_cast<float>(!shown || motions_[surface].by_hand ? value
                           : viewport_.reduced_motion          ? 1.0
                                                               : std::max(value, kRevealFloor));
  }
  if (director_ != nullptr) {
    director_->set_paused(ui::is_sheet(state_.screen));
  }
  if (state_.has_content()) {
    project_playback();
    if (state_.screen == UiScreen::Library) {
      refresh_visuals();
    }
  }
  if (!same_overlay_content(last_synced_, state_,
                            last_synced_visuals_revision_ == visuals_revision_)) {
    ++revision_;
    last_synced_visuals_revision_ = visuals_revision_;
    copy_without_library_data(last_synced_, state_);
  }
}

} // namespace spectrae::shell
