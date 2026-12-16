#pragma once

#include "app/director.hpp"
#include "ui/ui_state.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace spectrae::hosts::desktop {

// Keys the desktop host reacts to. main.cpp maps SDL keycodes onto these, so the controller and
// its tests never depend on SDL.
enum class Key : std::uint8_t {
  F,
  F11,
  H,
  Space,
  Tab,
  Escape,
  Q,
  Right,
  N,
  Left,
  P,
  L,
  V,
  B,
  D,
  E,
  I,
};

// What a key means before any state is consulted.
struct KeyBinding {
  enum class Kind : std::uint8_t {
    Ui,           // Dispatch `action`.
    Escape,       // Close the drawer, else hide the overlay, else quit.
    Quit,         // Quit at once.
    ToggleEngine, // Ask the host to switch visualizer engines.
  };
  Kind kind = Kind::Ui;
  ui::UiAction action = ui::UiAction::ToggleOverlay;
};

[[nodiscard]] KeyBinding binding_for(Key key);

// Work only the host can do (it owns the window and the engines).
enum class HostRequest : std::uint8_t {
  None,
  Quit,
  ApplyFullscreen, // Set the window mode to state().fullscreen.
  ToggleEngine,
};

// Pure desktop control logic: maps input to UiActions, applies them to the bound Director, drives
// OverlayAutoHide, and projects everything into a UiState. Time only comes from tick().
class DesktopController {
public:
  explicit DesktopController(
      bool fullscreen = true,
      double overlay_timeout_seconds = ui::OverlayAutoHide::kDefaultTimeoutSeconds);

  // The director whose presets the UI shows and controls; may be null. Rebind after the host
  // rebuilds its session (for example on an engine switch).
  void bind_director(app::Director* director);

  HostRequest handle_key(Key key);
  // Pointer position in viewport pixels. A click while the overlay is hidden only reveals it; a
  // click on a button triggers it; a click on empty space hides the overlay unless it is pinned.
  HostRequest handle_pointer_click(float x, float y);
  // Keeps a visible overlay on screen; never reveals a hidden one.
  void handle_pointer_motion();
  // Scrolls the open preset drawer vertically by `delta_y` viewport pixels (positive scrolls down
  // to later presets), clamping to the valid range and bumping `revision()` if the offset changes.
  void scroll_drawer(float delta_y);
  // True when the overlay and preset drawer are open and `(x, y)` lies inside the drawer panel.
  [[nodiscard]] bool is_point_in_drawer(float x, float y) const;
  HostRequest dispatch(ui::UiAction action);

  // Advances the overlay inactivity timer and refreshes the projected state.
  void tick(double dt_seconds);

  void set_viewport(const ui::Viewport& viewport);
  // Pointer on desktop, Touch on Android; hit-testing uses the layout for this mode.
  void set_input_mode(ui::InputMode mode);
  // Reports a window mode change the window manager made on its own.
  void set_fullscreen(bool fullscreen);
  void set_audio_label(std::string label);
  void set_audio_banner(std::string banner);
  void set_engine_label(std::string label);
  void set_frame_stats(float fps, float internal_scale);

  [[nodiscard]] const ui::UiState& state() const {
    return state_;
  }
  [[nodiscard]] const ui::Viewport& viewport() const {
    return viewport_;
  }
  [[nodiscard]] ui::InputMode input_mode() const {
    return input_mode_;
  }
  // Increments whenever state() changes in a way that alters the overlay's pixels, so hosts can
  // skip re-rasterizing an unchanged overlay.
  [[nodiscard]] std::uint64_t revision() const {
    return revision_;
  }

private:
  void sync();
  void refresh_drawer();

  app::Director* director_ = nullptr;
  ui::OverlayAutoHide auto_hide_;
  ui::UiState state_;
  ui::UiState last_synced_; // state_ as of the last revision bump.
  ui::Viewport viewport_ = ui::desktop_viewport();
  ui::InputMode input_mode_ = ui::InputMode::Pointer;
  std::uint64_t revision_ = 0;

  std::vector<std::string> drawer_preset_ids_;
  const app::Director* drawer_director_ = nullptr;
  bool drawer_dirty_ = true;
};

// Upper-case label for a preset tier, as the overlay shows it.
[[nodiscard]] std::string_view tier_label(const core::PresetMetadata& preset);

} // namespace spectrae::hosts::desktop
