#pragma once

#include "hosts/desktop/desktop_cli.hpp"

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace spectrae::hosts::desktop {

// Owns a unique directory under an existing parent and removes it on scope exit.
class TemporaryDirectory {
public:
  TemporaryDirectory(const std::filesystem::path& parent, std::string_view prefix,
                     std::error_code& ec);
  ~TemporaryDirectory();
  TemporaryDirectory(const TemporaryDirectory&) = delete;
  TemporaryDirectory& operator=(const TemporaryDirectory&) = delete;

  [[nodiscard]] const std::filesystem::path& path() const {
    return path_;
  }

private:
  std::filesystem::path path_;
};

// Where a run reads and writes what the user made. An empty path stores nothing.
struct UserDataPaths {
  std::filesystem::path preferences; // Likes and hidden visuals.
  std::filesystem::path settings;
  std::filesystem::path imported_dir;
};

// True when this run keeps its data in the user's folder: a packaged build (a preset pack next to
// the executable) that is not a selftest and has no --prefs.
[[nodiscard]] bool uses_user_folder(const DesktopCliOptions& options, bool packaged);

// Selftests store nothing. Other runs store beside --prefs, in an available user folder, or beside
// a source build's manifest. The caller handles an unavailable packaged user folder.
[[nodiscard]] UserDataPaths user_data_paths(const DesktopCliOptions& options,
                                            const std::optional<std::filesystem::path>& manifest,
                                            const std::filesystem::path& user_dir);

// Copies settings.json, preferences.json, and imported/ from `from` to `to`, each only when `to`
// has none, and leaves the originals. Returns the names it could not copy, of which nothing half
// copied is published. The optional callback runs after staging, just before publication.
[[nodiscard]] std::vector<std::string>
copy_user_data(const std::filesystem::path& from, const std::filesystem::path& to,
               const std::function<void(const std::filesystem::path&)>& before_publish = {});

} // namespace spectrae::hosts::desktop
