#pragma once

#include <SDL3/SDL.h>

namespace spectrae::hosts::desktop {

// SDL's video subsystem for the lifetime of the object.
struct SdlSession {
  bool ok = false;
  // SDL keeps the system's screensaver, display sleep, and idle daemons off while it runs. A
  // screensaver must leave them on, or the display never sleeps and a later lock never comes.
  explicit SdlSession(bool allow_screensaver = false) {
    if (allow_screensaver) {
      SDL_SetHint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER, "1");
    }
#if defined(__linux__)
    // GLES through EGL on X11 too, so libGLESv2 entry points match the current context.
    SDL_SetHint(SDL_HINT_VIDEO_FORCE_EGL, "1");
#elif defined(_WIN32)
    // Load RT_GROUP_ICON #1 (hosts/desktop/resources/spectrae.rc) onto the window class; leaving
    // SDL_HINT_WINDOWS_INTRESOURCE_ICON_SMALL unset lets Windows pick the DPI-matched small frame.
    SDL_SetHint(SDL_HINT_WINDOWS_INTRESOURCE_ICON, "1");
#endif
    ok = SDL_Init(SDL_INIT_VIDEO);
  }
  ~SdlSession() {
    SDL_Quit();
  }
  SdlSession(const SdlSession&) = delete;
  SdlSession& operator=(const SdlSession&) = delete;
};

} // namespace spectrae::hosts::desktop
