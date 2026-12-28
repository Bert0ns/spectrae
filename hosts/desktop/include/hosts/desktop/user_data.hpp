#pragma once

#include "hosts/desktop/desktop_cli.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace spectrae::hosts::desktop {

// Where a run reads and writes what the user made. An empty path stores nothing.
struct UserDataPaths {
  std::filesystem::path preferences; // Likes and hidden visuals.
  std::filesystem::path settings;
  std::filesystem::path imported_dir;
};

// True when this run keeps its data in the user's folder: a packaged build (a preset pack next to
// the executable) that is not a selftest and has no --prefs.
[[nodiscard]] bool uses_user_folder(const DesktopCliOptions& options, bool packaged);

// Beside --prefs; else in `user_dir`, when not empty; else beside the manifest; else nowhere (a
// source build playing the fixtures).
[[nodiscard]] UserDataPaths user_data_paths(const DesktopCliOptions& options,
                                            const std::optional<std::filesystem::path>& manifest,
                                            const std::filesystem::path& user_dir);

// Copies settings.json, preferences.json, and imported/ from `from` to `to`, each only when `to`
// has none, and leaves the originals. Returns the names it could not copy, of which nothing half
// copied stays in `to`.
[[nodiscard]] std::vector<std::string> copy_user_data(const std::filesystem::path& from,
                                                      const std::filesystem::path& to);

} // namespace spectrae::hosts::desktop
