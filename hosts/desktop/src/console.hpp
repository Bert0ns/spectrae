#pragma once

#include <SDL3/SDL.h>

#include <span>
#include <string_view>

namespace spectrae::hosts::desktop {

// The Windows executable has no console of its own. Prints to the terminal that started it, if any,
// and leaves output redirected to a file or pipe alone. Call first in main. No-op elsewhere.
void attach_parent_console(std::span<const std::string_view> args);

// Prints a fatal error to stderr. On Windows it also shows a message box when nobody could read
// stderr, except in runs that end by themselves (--selftest, --frames), which must never block.
void report_fatal(std::string_view message, SDL_Window* parent = nullptr);

} // namespace spectrae::hosts::desktop
