#pragma once

#include "hosts/desktop/desktop_controller.hpp"
#include "ui/ui_state.hpp"

#include <cstdint>
#include <optional>

namespace spectrae::hosts::android {

// On a television, `viewport` in the TV layout, 720 dp high (docs/ui/spec.md): 1920 x 1080 is
// 1280 x 720 dp, whatever density Android reports. Anything else keeps its viewport.
[[nodiscard]] ui::Viewport fit_television(ui::Viewport viewport, bool television);

// The key functions take android.view.KeyEvent key codes, which SDL passes on unchanged in
// SDL_KeyboardEvent::raw, whether it counts the remote as a keyboard or as a gamepad. Only a
// television uses them.

// The controller key a remote's or gamepad's key stands for; nothing for any other key.
[[nodiscard]] std::optional<desktop::Key> remote_key(std::int32_t key_code);

// A music key (play, pause, skip, rewind). SDL keeps every key from Android, so the host has to
// send these on to the app that plays.
[[nodiscard]] bool is_player_key(std::int32_t key_code);

struct TvPress {
  desktop::HostRequest request = desktop::HostRequest::None;
  std::optional<std::int32_t> player_key; // For the host to send on.
};

// One key press. `repeat` marks the presses of a held key, which only move the focus or scroll on
// an open screen: a held arrow never runs through visuals, and a held OK or Back acts once.
[[nodiscard]] TvPress press_tv_key(desktop::DesktopController& controller, std::int32_t key_code,
                                   bool repeat);

} // namespace spectrae::hosts::android
