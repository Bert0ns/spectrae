#include "hosts/android/tv_input.hpp"

namespace spectrae::hosts::android {
namespace {

using desktop::Key;

constexpr float kTvHeightDp = 720.0F;

// android.view.KeyEvent.KEYCODE_*.
constexpr std::int32_t kBack = 4;
constexpr std::int32_t kDpadUp = 19;
constexpr std::int32_t kDpadDown = 20;
constexpr std::int32_t kDpadLeft = 21;
constexpr std::int32_t kDpadRight = 22;
constexpr std::int32_t kDpadCenter = 23;
constexpr std::int32_t kEnter = 66;
constexpr std::int32_t kHeadsetHook = 79;
constexpr std::int32_t kMenu = 82;
constexpr std::int32_t kMediaPlayPause = 85;
constexpr std::int32_t kMediaFastForward = 90; // 86 to 89: stop, next, previous, rewind.
constexpr std::int32_t kButtonA = 96;
constexpr std::int32_t kButtonB = 97;
constexpr std::int32_t kButtonStart = 108;
constexpr std::int32_t kButtonSelect = 109;
constexpr std::int32_t kEscape = 111;
constexpr std::int32_t kMediaPlay = 126;
constexpr std::int32_t kMediaPause = 127;
constexpr std::int32_t kNumpadEnter = 160;

bool is_arrow(Key key) {
  return key == Key::Up || key == Key::Down || key == Key::Left || key == Key::Right;
}

} // namespace

ui::Viewport fit_television(ui::Viewport viewport, bool television) {
  if (television) {
    viewport.is_tv = true;
    viewport.density_scale = static_cast<float>(viewport.height) / kTvHeightDp;
  }
  return viewport;
}

std::optional<Key> remote_key(std::int32_t key_code) {
  switch (key_code) {
  case kDpadUp:
    return Key::Up;
  case kDpadDown:
    return Key::Down;
  case kDpadLeft:
    return Key::Left;
  case kDpadRight:
    return Key::Right;
  case kDpadCenter:
  case kEnter:
  case kNumpadEnter:
  case kButtonA:
    return Key::Enter;
  case kBack:
  case kEscape:
  case kButtonB:
  case kButtonSelect:
    return Key::Escape;
  case kMenu:
  case kButtonStart:
    return Key::S;
  default:
    return std::nullopt;
  }
}

bool is_player_key(std::int32_t key_code) {
  return key_code == kHeadsetHook ||
         (key_code >= kMediaPlayPause && key_code <= kMediaFastForward) || key_code == kMediaPlay ||
         key_code == kMediaPause;
}

TvPress press_tv_key(desktop::DesktopController& controller, std::int32_t key_code, bool repeat) {
  if (is_player_key(key_code)) {
    return {.player_key = repeat ? std::nullopt : std::optional(key_code)};
  }
  const std::optional<Key> key = remote_key(key_code);
  if (!key) {
    return {};
  }
  const ui::UiScreen screen = controller.state().screen;
  if (repeat && (!is_arrow(*key) || screen == ui::UiScreen::None)) {
    return {};
  }
  // Menu opens Settings from the visual or the controls and closes it again. Over another sheet it
  // would leave the way back behind.
  if (*key == Key::S && ui::is_sheet(screen) && screen != ui::UiScreen::Settings) {
    return {};
  }
  return {.request = controller.handle_key(*key)};
}

} // namespace spectrae::hosts::android
