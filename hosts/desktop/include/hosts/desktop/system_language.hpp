#pragma once

#include "ui/language.hpp"

#include <SDL3/SDL_locale.h>
#include <SDL3/SDL_stdinc.h>

namespace spectrae::hosts::desktop {

// The UI language for the first of the system's preferred languages. English without any. For the
// hosts' main files: the libraries beside them have no SDL.
[[nodiscard]] inline ui::Language system_language() {
  int count = 0;
  SDL_Locale** const locales = SDL_GetPreferredLocales(&count);
  const ui::Language language =
      locales != nullptr && count > 0 ? ui::language_for(locales[0]->language) : ui::Language{};
  SDL_free(locales);
  return language;
}

} // namespace spectrae::hosts::desktop
