#include "hosts/desktop/user_data.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <chrono>
#include <windows.h>
#else
#include <fcntl.h>
#include <linux/fs.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <cerrno>
#include <cstdlib>
#endif

#include <array>
#include <string_view>
#include <system_error>

namespace spectrae::hosts::desktop {
namespace {

namespace fs = std::filesystem;

bool publish_new(const fs::path& staged, const fs::path& target) {
#ifdef _WIN32
  if (MoveFileExW(staged.c_str(), target.c_str(), 0) != 0) {
    return true;
  }
#else
  if (::syscall(SYS_renameat2, AT_FDCWD, staged.c_str(), AT_FDCWD, target.c_str(),
                RENAME_NOREPLACE) == 0) {
    return true;
  }
#endif
  // Another instance may have published the item while we were copying it.
  std::error_code ec;
  return fs::exists(fs::symlink_status(target, ec));
}

} // namespace

TemporaryDirectory::TemporaryDirectory(const fs::path& parent, std::string_view prefix,
                                       std::error_code& ec) {
#ifdef _WIN32
  const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  for (unsigned attempt = 0;; ++attempt) {
    const fs::path candidate =
        parent / (std::string(prefix) + std::to_string(stamp) + "-" + std::to_string(attempt));
    if (fs::create_directory(candidate, ec)) {
      path_ = candidate;
      break;
    }
    if (ec && ec != std::errc::file_exists) {
      break;
    }
  }
#else
  std::string candidate = (parent / (std::string(prefix) + "XXXXXX")).native();
  if (::mkdtemp(candidate.data()) == nullptr) {
    ec.assign(errno, std::generic_category());
  } else {
    ec.clear();
    path_ = candidate;
  }
#endif
}

TemporaryDirectory::~TemporaryDirectory() {
  if (!path_.empty()) {
    std::error_code ec;
    fs::remove_all(path_, ec);
  }
}

bool uses_user_folder(const DesktopCliOptions& options, bool packaged) {
  return packaged && !options.selftest && !options.prefs;
}

UserDataPaths user_data_paths(const DesktopCliOptions& options,
                              const std::optional<fs::path>& manifest, const fs::path& user_dir) {
  fs::path dir;
  if (options.selftest) {
    return {};
  }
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

std::vector<std::string>
copy_user_data(const fs::path& from, const fs::path& to,
               const std::function<void(const fs::path&)>& before_publish) {
  constexpr std::array<std::string_view, 3> kNames{"settings.json", "preferences.json", "imported"};
  std::vector<std::string> failed;
  for (const std::string_view name : kNames) {
    const fs::path source = from / name;
    const fs::path target = to / name;
    std::error_code ec;
    const fs::file_status source_status = fs::status(source, ec);
    if (ec && ec != std::errc::no_such_file_or_directory) {
      failed.emplace_back(name);
      continue;
    }
    if (!fs::exists(source_status)) {
      continue;
    }
    if (fs::exists(fs::symlink_status(target, ec))) {
      continue;
    }
    fs::create_directories(to, ec);
    if (ec) {
      failed.emplace_back(name);
      continue;
    }
    const TemporaryDirectory staging(to, ".spectrae-migration-", ec);
    if (ec) {
      failed.emplace_back(name);
      continue;
    }
    const fs::path staged = staging.path() / name;
    fs::copy(source, staged, fs::copy_options::recursive, ec);
    if (ec) {
      failed.emplace_back(name);
      continue;
    }
    if (before_publish) {
      before_publish(target);
    }
    if (!publish_new(staged, target)) {
      failed.emplace_back(name);
    }
  }
  return failed;
}

} // namespace spectrae::hosts::desktop
