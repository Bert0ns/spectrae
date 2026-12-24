#include "console.hpp"

#include "hosts/desktop/system_language.hpp"
#include "ui/words.hpp"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdio>
#include <cstdlib>
#endif

#include <algorithm>
#include <iostream>
#include <string>

namespace spectrae::hosts::desktop {
namespace {

bool g_show_message_box = false;

#ifdef _WIN32
bool is_open(HANDLE handle) {
  return handle != nullptr && handle != INVALID_HANDLE_VALUE &&
         GetFileType(handle) != FILE_TYPE_UNKNOWN;
}

// Points `stream` at the attached console unless `original`, its handle from before attaching, is
// a file, a pipe, or NUL.
void connect(std::FILE* stream, DWORD id, HANDLE original) {
  DWORD mode = 0;
  if (is_open(original) && GetConsoleMode(original, &mode) == 0) {
    SetStdHandle(id, original); // AttachConsole may have replaced it.
    return;
  }
  std::FILE* reopened = nullptr;
  freopen_s(&reopened, "CONOUT$", "w", stream);
}
#endif

} // namespace

void attach_parent_console([[maybe_unused]] std::span<const std::string_view> args) {
#ifdef _WIN32
  // Without a console the C runtime would report its own errors in a dialog.
  _set_error_mode(_OUT_TO_STDERR);
  HANDLE const out = GetStdHandle(STD_OUTPUT_HANDLE);
  HANDLE const err = GetStdHandle(STD_ERROR_HANDLE);
  if (AttachConsole(ATTACH_PARENT_PROCESS) != 0) {
    connect(stdout, STD_OUTPUT_HANDLE, out);
    connect(stderr, STD_ERROR_HANDLE, err);
    return;
  }
  // Read from the raw arguments, because a command line that does not parse is an error to report.
  g_show_message_box = !is_open(err) && std::ranges::none_of(args, [](std::string_view arg) {
    return arg == "--selftest" || arg == "--frames";
  });
#endif
}

void report_fatal(std::string_view message, SDL_Window* parent) {
  std::cerr << "spectrae_desktop: " << message << "\n";
  if (g_show_message_box) {
    std::string text(ui::words::kFatalError.in(system_language()));
    text += "\n\n";
    text += message; // Technical, and in English like the logs.
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Spectrae", text.c_str(), parent);
  }
}

} // namespace spectrae::hosts::desktop
