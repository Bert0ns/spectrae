#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <vector>

namespace spectrae::hosts::desktop {

// The files chosen in the system's dialogs, kept until the window loop takes them. SDL may answer
// from another thread, and after the window closed. The callbacks may run on any thread; use the
// rest from the thread that opens the dialogs.
class PendingDialogs {
public:
  PendingDialogs();

  // The `userdata` for one dialog. It keeps the results alive without this object, and the callback
  // frees it: pass it with one of the two below to a dialog that calls back exactly once.
  [[nodiscard]] void* new_callback_data() const;

  // SDL_DialogFileCallback: `files` is null after an error and empty after a cancel.
  static void on_import_chosen(void* callback_data, const char* const* files, int filter);
  static void on_export_chosen(void* callback_data, const char* const* files, int filter);

  [[nodiscard]] std::vector<std::filesystem::path> take_imports();
  [[nodiscard]] std::optional<std::filesystem::path> take_export();

private:
  struct Results;
  std::shared_ptr<Results> results_;
};

} // namespace spectrae::hosts::desktop
