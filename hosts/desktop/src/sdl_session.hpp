#pragma once

#include <SDL3/SDL.h>

namespace spectrae::hosts::desktop {

// SDL's video subsystem for the lifetime of the object.
struct SdlSession {
  bool ok = false;
  SdlSession() {
#if defined(__linux__)
    // GLES through EGL on X11 too, so libGLESv2 entry points match the current context.
    SDL_SetHint(SDL_HINT_VIDEO_FORCE_EGL, "1");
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
