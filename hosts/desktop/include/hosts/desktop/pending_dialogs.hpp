#pragma once

#include <filesystem>
#include <optional>
#include <vector>

namespace spectrae::hosts::desktop {

// The files chosen in the system's dialogs, kept until the window loop takes them. SDL may answer
// from another thread, after this object is gone, or never: quitting with a Linux portal dialog
// open drops the request. So `userdata` is a number, not a pointer. The destructor forgets the open
// requests, and an answer to a forgotten one is ignored. The callbacks may run on any thread; use
// the rest from the thread that opens the dialogs.
class PendingDialogs {
public:
  PendingDialogs() = default;
  ~PendingDialogs();

  PendingDialogs(const PendingDialogs&) = delete;
  PendingDialogs& operator=(const PendingDialogs&) = delete;
  PendingDialogs(PendingDialogs&&) = delete;
  PendingDialogs& operator=(PendingDialogs&&) = delete;

  // The `userdata` for one dialog, to pass with one of the two callbacks below.
  [[nodiscard]] void* new_request();

  // SDL_DialogFileCallback: `files` is null after an error and empty after a cancel.
  static void on_import_chosen(void* request, const char* const* files, int filter);
  static void on_export_chosen(void* request, const char* const* files, int filter);

  [[nodiscard]] std::vector<std::filesystem::path> take_imports();
  [[nodiscard]] std::optional<std::filesystem::path> take_export();

private:
  // Guarded by the mutex of the open requests.
  std::vector<std::filesystem::path> imports_;
  std::optional<std::filesystem::path> export_path_;
};

} // namespace spectrae::hosts::desktop
