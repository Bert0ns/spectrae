#include "adapters/media_windows/windows_media_control.hpp"

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <array>

namespace spectrae::adapters::media_windows {

std::uint16_t media_virtual_key(ports::MediaCommand command) noexcept {
  switch (command) {
  case ports::MediaCommand::Previous:
    return VK_MEDIA_PREV_TRACK;
  case ports::MediaCommand::PlayPause:
    return VK_MEDIA_PLAY_PAUSE;
  case ports::MediaCommand::Next:
    return VK_MEDIA_NEXT_TRACK;
  }
  return VK_MEDIA_PLAY_PAUSE;
}

void WindowsMediaControl::send(ports::MediaCommand command) {
  std::array<INPUT, 2> events{}; // Down, then up.
  for (INPUT& event : events) {
    event.type = INPUT_KEYBOARD;
    event.ki.wVk = media_virtual_key(command);
    event.ki.dwFlags = KEYEVENTF_EXTENDEDKEY;
  }
  events[1].ki.dwFlags |= KEYEVENTF_KEYUP;
  // Windows may refuse, for example while an elevated window has the focus. Then nothing happens.
  (void)SendInput(static_cast<UINT>(events.size()), events.data(), sizeof(INPUT));
}

} // namespace spectrae::adapters::media_windows
