#pragma once

#include "app/director.hpp"
#include "core/user_settings.hpp"
#include "ports/i_media_control.hpp"
#include "ui/layout.hpp"
#include "ui/ui_state.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace spectrae::shell {

// Keys the desktop host reacts to. main.cpp maps SDL keycodes onto these, so the controller and
// its tests never depend on SDL.
enum class Key : std::uint8_t {
  F,
  F11,
  H,
  Space, // Presses the focus like Enter; with none shown, shows the controls.
  Tab,
  Escape,
  Q,
  Enter,
  Right,
  N,
  Left,
  P,
  Up,
  Down,
  L,
  V,
  B,
  D,
  M,
  S,
  Z,
};

// What a key means while it neither moves nor presses the focus.
struct KeyBinding {
  enum class Kind : std::uint8_t {
    Ui,   // Dispatch `action` with `args`.
    Back, // Close the sheet, else hide the controls, else quit.
    Quit, // Quit at once.
  };
  Kind kind = Kind::Ui;
  ui::UiAction action = ui::UiAction::ShowOverlay;
  ui::UiActionArgs args{};
};

[[nodiscard]] KeyBinding binding_for(Key key);

// Work only the host can do (it owns the window and the sound).
enum class HostRequest : std::uint8_t {
  None,
  Quit,
  ApplyFullscreen,        // Set the window mode to state().fullscreen.
  RequestAudioPermission, // First-run Allow and start button.
  StartDemoBeat,          // First-run Try it with a demo beat button.
  AllowAudioAccess,       // No sound yet Allow access / Settings Allow button.
  UseDevice,              // Settings Listening to: this device / desktop output device.
  UseMicrophone,          // No sound yet / Settings Microphone choice.
  LeaveDemoBeat,          // User switched away from the in-memory demo beat.
  ImportVisuals,          // Settings Your visuals -> Add visuals.
  ExportLiked,            // Settings Your visuals -> Export liked.
  OpenSourceCode,         // About Source code: ui::kSourceUrl in the browser.
  OpenPrivacyPolicy,      // About Privacy policy: ui::kPrivacyPolicyUrl in the browser.
};

// The UI state machine of both hosts: maps input to UiActions, applies them to the bound Director,
// decides which screen is open and which message shows, and projects everything into a UiState.
// Time only comes from tick().
class Controller {
public:
  static constexpr double kNoSoundTimeoutSeconds = 10.0;
  static constexpr float kSilenceRmsThreshold = 0.001F;

  explicit Controller(bool fullscreen = true);

  // The director that plays now. Pass null before destroying it. The first one after an update from
  // a version with the Spectrum style opens on Spectrum bars, so call set_settings() before.
  void bind_director(app::Director* director);

  // The stored choices this class reads and changes. The host loads and saves them.
  void set_settings(core::UserSettings settings);
  [[nodiscard]] const core::UserSettings& settings() const {
    return settings_;
  }
  // Shows the first-run screen if the photosensitivity warning has not been accepted yet.
  // Hosts skip this in selftests and headless tools.
  void show_first_run_if_needed();
  // The one-time TV hint with the remote's keys, for 8 seconds or until the first key. Only on a
  // TV viewport with nothing open. Hosts call show_first_run_if_needed() first, which starts it
  // when there is no first-run screen; accepting the first-run screen starts it too.
  void show_start_hint();
  // Enables the 10 s silence timer that opens No sound yet once. Hosts leave this off in
  // selftests and headless tools.
  void set_no_sound_enabled(bool enabled);
  // Declares that the host can listen through a microphone, so the UI offers it. Off until a host
  // says so.
  void set_microphone_supported(bool supported);
  // Declares whether the host can import visuals. On until a host says otherwise; off, Settings
  // says why instead of offering the button.
  void set_import_supported(bool supported);
  // Reports whether the display is really synchronized, after the host tried to apply
  // UserSettings::vsync. Settings has a V-sync row once a host called this, and no switch in it
  // when the driver refused the setting. The setting itself stays, for a driver that accepts it.
  void set_vsync_in_use(bool in_use);
  // Shows the music controls and sends them to `media`, which must outlive the controller. Null,
  // the default, for a host that cannot control other apps.
  void set_media_control(ports::IMediaControl* media);
  // The language of every text from now on, English until a host sets it. A message on screen, or
  // waiting for an Undo to end, keeps its words.
  void set_language(ui::Language language);
  // The version and license texts About shows.
  void set_app_info(std::shared_ptr<const ui::AppInfo> info);
  // Reports whether Android microphone permission is granted. If denied right after the user
  // requested it, opens No sound yet with Allow access (unless suppressed).
  void set_audio_permission_granted(bool granted);
  // Switches the in-memory demo beat flag (never stored in UserSettings).
  [[nodiscard]] bool demo_mode() const {
    return demo_mode_;
  }
  void set_demo_mode(bool enabled);
  // Leaves demo mode and returns HostRequest::LeaveDemoBeat when it was active.
  HostRequest exit_demo_mode();

  // Arrows move the focus in a sheet, and with a remote (InputMode::DPad) in the controls too.
  // Anywhere else they act on the visual.
  HostRequest handle_key(Key key);
  // Pointer position in viewport pixels. A click on a button triggers it. On the visual it shows or
  // hides the controls, or closes the sheet beside it.
  HostRequest handle_pointer_click(float x, float y);
  // Pointer position in viewport pixels, outside the viewport once it left the window. Keeps
  // visible controls on screen and never reveals hidden ones. The button under it is hovered, and
  // gets its tooltip after half a second.
  void handle_pointer_motion(float x, float y);
  // Scrolls the open library or list by turns of a mouse wheel, positive away from the user (up).
  // Returns true if the scroll offset actually changed.
  bool scroll_by_wheel(float notches);
  // Scrolls the open library grid vertically by `delta_y` viewport pixels (positive scrolls down
  // to later visuals), clamping to the valid range and bumping `revision()` if the offset changes.
  // Returns true if the scroll offset actually changed.
  bool scroll_library(float delta_y);
  // Scrolls the open library filter chip strip horizontally by `delta_x` viewport pixels
  // (positive scrolls right to later chips), clamping to the valid range. Returns true if the
  // scroll offset actually changed.
  bool scroll_library_chips(float delta_x);
  // Scrolls the open list of rows (Settings, Listening to, About) or license text vertically by
  // `delta_y` viewport pixels (positive scrolls down), clamping to the valid range and bumping
  // `revision()` if the offset changes.
  bool scroll_settings(float delta_y);
  // True when `(x, y)` lies inside the open panel of Settings, or of another list while it scrolls.
  [[nodiscard]] bool is_point_in_settings(float x, float y) const;
  // True when Settings is open and `(x, y)` lies inside the bass reaction slider hit area.
  [[nodiscard]] bool is_point_in_settings_slider(float x, float y) const;
  // Updates the bass reaction slider to the stepped value (0..200, step 10) at viewport X `x`.
  bool set_bass_slider_at(float x);
  // True when the library is open and `(x, y)` lies inside its panel.
  [[nodiscard]] bool is_point_in_library(float x, float y) const;
  // True when the library is open and `(x, y)` lies inside its filter chip strip.
  [[nodiscard]] bool is_point_in_library_chips(float x, float y) const;
  // True when a drag down from `(x, y)` pulls the open drawer: from its header at any time, and
  // from its content while that is at its top. Never where the sheet is no drawer.
  [[nodiscard]] bool can_pull_drawer(float x, float y) const;
  // A finger moves the open drawer. grab_drawer() takes it where it is now, pull_drawer() puts
  // it `distance` viewport pixels below that place (above it when negative, up to its full height),
  // and release_drawer() closes the sheet or lets the drawer go back up, from where it is. A new
  // screen or viewport takes it out of the finger's hold, and then the last two do nothing.
  void grab_drawer();
  void pull_drawer(float distance);
  void release_drawer(bool close);
  // True when nothing of the overlay is under `(x, y)`: no widget, and no opaque screen.
  [[nodiscard]] bool is_point_on_visual(float x, float y) const;
  // Screen reader entry points (Android TalkBack). press_widget() triggers a widget by id, the same
  // UiAction path a tap on it takes; the bass slider ignores it. focus_widget() moves the focus to
  // a focusable widget and scrolls it into view, without showing the focus ring.
  HostRequest press_widget(std::string_view widget_id);
  void focus_widget(std::string_view widget_id);
  // While a screen reader runs, the controls show at once and never hide on their own.
  void set_screen_reader_active(bool active);
  [[nodiscard]] bool screen_reader_active() const {
    return screen_reader_active_;
  }
  // While the first-run screen is open, only its own actions and ToggleFullscreen do anything.
  HostRequest dispatch(ui::UiAction action, const ui::UiActionArgs& args = {});

  // Advances the message and auto-hide timers and refreshes the projected state.
  void tick(double dt_seconds);

  void set_viewport(const ui::Viewport& viewport);
  // Pointer on desktop, Touch on Android; hit-testing uses the layout for this mode.
  void set_input_mode(ui::InputMode mode);
  // Reports a window mode change the window manager made on its own.
  void set_fullscreen(bool fullscreen);
  void set_audio_label(std::string label);
  void set_audio_banner(std::string banner);
  void set_audio_output_devices(std::vector<ui::AudioDeviceOption> devices);
  void set_frame_stats(float fps, float internal_scale);
  // Displays a one-line status message (e.g. import/export result or preset load failure).
  void show_status_message(std::string text);
  void show_status_message(const ui::Phrase& text);
  // Goes up with every status message shown, so a repeated one still counts as new.
  [[nodiscard]] std::uint64_t message_serial() const {
    return message_serial_;
  }

  [[nodiscard]] const ui::UiState& state() const {
    return state_;
  }
  [[nodiscard]] const ui::Viewport& viewport() const {
    return viewport_;
  }
  [[nodiscard]] ui::InputMode input_mode() const {
    return input_mode_;
  }
  // Whether a host with a mouse shows its cursor: in full screen only with the controls, with an
  // Undo offered, or for 2 seconds after the pointer moved.
  [[nodiscard]] bool cursor_visible() const {
    return !state_.fullscreen || state_.overlay_visible() || ui::offers_undo(state_.message) ||
           pointer_awake_left_ > 0.0;
  }
  // True while an opaque full-screen screen hides the visual, so not while it is still coming in.
  // The host then calls Session::tick_covered() and measures no frame cost.
  [[nodiscard]] bool visual_covered() const {
    return ui::covers_visual(state_.screen, viewport_) &&
           state_.reveals[ui::panel_surface(state_.screen)] >= 1.0F;
  }
  // Increments whenever state() changes in a way that alters the overlay's pixels, so hosts can
  // skip re-rasterizing an unchanged overlay.
  [[nodiscard]] std::uint64_t revision() const {
    return revision_;
  }
  // The layout of state(), for hit tests and renderers: computed on the first call after a change
  // of revision(), viewport(), or input_mode(). The reference holds until the next call of a
  // non-const function, which is why each of those ends with sync() if it changed `state_`.
  [[nodiscard]] const ui::LayoutResult& layout() const;

private:
  // Layout for non-const methods that may have mutated `state_` before calling sync().
  [[nodiscard]] const ui::LayoutResult& live_layout();
  // Layout for code that still reads it after a change that may lay out again.
  [[nodiscard]] std::shared_ptr<const ui::LayoutResult> hold_layout();
  HostRequest go_back();
  HostRequest press(const ui::WidgetBox& widget);
  HostRequest press(const ui::LayoutResult& current, std::string_view widget_id);
  void open_screen(ui::UiScreen screen);
  void close_screen();
  void set_screen(ui::UiScreen screen);
  void show_message(ui::UiMessage message);
  void clear_message();
  void hide_visual();
  void restore_hidden();
  void restore_visual(const std::string& id);
  void focus_undo();
  void set_status_message(std::string text);
  void apply_skip_flashing();
  void apply_bass_reaction();
  void finish_first_run(bool demo);
  void open_no_sound();
  void move_focus(ui::DPadKey direction);
  // TV library: what each row last had the focus on and how far it is scrolled follows the focus.
  void settle_tv_library();
  [[nodiscard]] bool tv_library() const {
    return viewport_.is_tv && state_.screen == ui::UiScreen::Library;
  }
  // Focus goes back to the button that opened a sheet when the sheet closes.
  void remember_focus();
  void restore_focus();
  void dismiss_start_hint();
  void focus_next();
  void forget_visuals();
  void scroll_library_to_current();
  void open_library_filter();
  void reveal_library_chip(ui::LibraryFilter filter);
  void reveal_library_focus(const ui::LibraryScrollInfo& scroll);
  void reveal_settings_focus(const ui::LayoutResult& current);
  // Where the open list of rows or license text keeps its offset; null for other screens.
  [[nodiscard]] float* list_scroll_offset();
  void rebuild_library_cache(std::optional<ui::LibraryCounts> known_counts = std::nullopt);
  void hover(std::string id);
  // Keeps drawing `surface`, which is about to go, from the current state until it has faded.
  void leave_behind(ui::Surface surface);
  // The drawer of `next` takes the place of the drawers in view, which fade where they are.
  // Returns how many pixels of them show.
  float replace_drawers(ui::UiScreen next);
  void drop_motion();
  void let_go_of_drawer();
  void advance_motion(double dt_seconds);
  void sync();
  void control_music(ports::MediaCommand command);
  void poll_music(double dt_seconds);
  void project_playback();
  void refresh_visuals();

  app::Director* director_ = nullptr;
  ports::IMediaControl* media_ = nullptr;
  double music_poll_left_ = 0.0; // Until the controls ask again whether music is playing.
  core::UserSettings settings_;
  ui::OverlayAutoHide auto_hide_;
  // Where a closing sheet goes: Settings when it was opened from there, else the controls.
  ui::UiScreen return_to_ = ui::UiScreen::Controls;
  ui::UiMessage message_ = ui::UiMessage::None; // state_.message may suppress it.
  std::string custom_message_;
  std::string pending_status_; // A status message that waits for an Undo to end.
  std::uint64_t message_serial_ = 0;
  double message_left_ = 0.0;
  double heart_left_ = 0.0;
  double pointer_awake_left_ = 0.0;       // Since the last move, for cursor_visible().
  std::string undo_id_;                   // The visual Undo brings back.
  std::vector<std::string> restored_ids_; // What Undo of Restore all hides again.
  // The slide and fade of one surface.
  struct Motion {
    bool shown = false;
    double value = 0.0;   // How far it has come in, 0 to 1.
    double from = 0.0;    // `value` when the running motion began.
    double time = 1.0;    // How much of that motion has passed, 0 to 1.
    bool by_hand = false; // A finger set `from`, so `value` is drawn as it is.
  };
  // The drawer while a finger holds it.
  struct DrawerPull {
    double from = 0.0;     // Its reveal when the finger took it.
    double distance = 0.0; // How many pixels a reveal of 1 is.
  };
  std::optional<DrawerPull> drawer_pull_;
  std::array<Motion, ui::kSurfaceCount> motions_{}; // By ui::Surface.
  double hover_seconds_ = 0.0;
  bool no_sound_enabled_ = false;
  bool no_sound_shown_ = false;
  bool awaiting_permission_ = false;
  bool demo_mode_ = false;
  bool screen_reader_active_ = false;
  double silence_seconds_ = 0.0;
  double start_hint_left_ = 0.0;
  // The focus before each sheet opened from the controls or Settings, innermost last.
  std::vector<std::string> focus_stack_;

  ui::UiState state_;
  ui::UiState last_synced_; // state_ as of the last revision bump (without visuals/cache).
  std::uint64_t visuals_revision_ = 0;
  std::uint64_t last_synced_visuals_revision_ = 0;
  const core::PresetCatalog* visuals_catalog_ = nullptr;
  std::uint64_t visuals_catalog_revision_ = 0;
  bool visuals_dirty_ = true;
  ui::Viewport viewport_ = ui::desktop_viewport();
  ui::InputMode input_mode_ = ui::InputMode::Pointer;
  std::uint64_t revision_ = 0;
  mutable std::shared_ptr<const ui::LayoutResult> layout_; // The last synced layout.
  mutable std::optional<std::uint64_t> layout_revision_;
  std::shared_ptr<const ui::LayoutResult> unsynced_layout_; // Temporary layout before sync().
};

} // namespace spectrae::shell
