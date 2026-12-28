#include "hosts/desktop/user_data.hpp"

#include <array>
#include <string_view>
#include <system_error>

namespace spectrae::hosts::desktop {
namespace {

namespace fs = std::filesystem;

// Copies `source` to a temporary name first, so `target` is complete or absent.
bool copy_new(const fs::path& source, const fs::path& target) {
  fs::path temporary = target;
  temporary += ".tmp";
  std::error_code ec;
  fs::remove_all(temporary, ec); // Left by a start that was killed.
  fs::create_directories(target.parent_path(), ec);
  if (!ec) {
    fs::copy(source, temporary, fs::copy_options::recursive, ec);
  }
  if (!ec) {
    fs::rename(temporary, target, ec);
  }
  if (!ec) {
    return true;
  }
  std::error_code ignored;
  fs::remove_all(temporary, ignored);
  return false;
}

} // namespace

bool uses_user_folder(const DesktopCliOptions& options, bool packaged) {
  return packaged && !options.selftest && !options.prefs;
}

UserDataPaths user_data_paths(const DesktopCliOptions& options,
                              const std::optional<fs::path>& manifest, const fs::path& user_dir) {
  fs::path dir;
  if (options.prefs) {
    dir = options.prefs->parent_path();
  } else if (!user_dir.empty()) {
    dir = user_dir;
  } else if (manifest) {
    dir = manifest->parent_path();
  } else {
    return {};
  }
  return {.preferences = options.prefs.value_or(dir / "preferences.json"),
          .settings = dir / "settings.json",
          .imported_dir = dir / "imported"};
}

std::vector<std::string> copy_user_data(const fs::path& from, const fs::path& to) {
  constexpr std::array<std::string_view, 3> kNames{"settings.json", "preferences.json", "imported"};
  std::vector<std::string> failed;
  for (const std::string_view name : kNames) {
    const fs::path source = from / name;
    const fs::path target = to / name;
    std::error_code ec;
    if (!fs::exists(source, ec) || fs::exists(target, ec)) {
      continue;
    }
    if (!copy_new(source, target)) {
      failed.emplace_back(name);
    }
  }
  return failed;
}

} // namespace spectrae::hosts::desktop
