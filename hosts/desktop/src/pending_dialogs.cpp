#include "hosts/desktop/pending_dialogs.hpp"

#include <cstdint>
#include <exception>
#include <iostream>
#include <map>
#include <mutex>
#include <string>
#include <utility>

namespace spectrae::hosts::desktop {
namespace {

struct OpenRequests {
  std::mutex mutex;
  std::uintptr_t last_id = 0;
  std::map<std::uintptr_t, PendingDialogs*> owners;

  // Closes the request. Null when its owner is gone. Call it with the mutex held.
  PendingDialogs* close(void* request) {
    const auto it = owners.find(reinterpret_cast<std::uintptr_t>(request));
    return it == owners.end() ? nullptr : owners.extract(it).mapped();
  }
};

// Never destroyed: SDL's detached dialog thread may answer while the process exits.
OpenRequests& open_requests() {
  static OpenRequests& requests = *new OpenRequests;
  return requests;
}

// Throws when a name does not convert to a path.
std::vector<std::filesystem::path> to_paths(const char* const* files) {
  std::vector<std::filesystem::path> paths;
  for (; files != nullptr && *files != nullptr; ++files) {
    if (**files != '\0') {
      paths.emplace_back(std::u8string(reinterpret_cast<const char8_t*>(*files)));
    }
  }
  return paths;
}

void report(const std::exception& e) {
  std::cerr << "spectrae_desktop: file dialog: " << e.what() << "\n";
}

} // namespace

PendingDialogs::~PendingDialogs() {
  OpenRequests& requests = open_requests();
  const std::lock_guard lock(requests.mutex);
  std::erase_if(requests.owners, [this](const auto& entry) { return entry.second == this; });
}

void* PendingDialogs::new_request() {
  OpenRequests& requests = open_requests();
  const std::lock_guard lock(requests.mutex);
  requests.owners.emplace(++requests.last_id, this);
  return reinterpret_cast<void*>(requests.last_id);
}

void PendingDialogs::on_import_chosen(void* request, const char* const* files, int /*filter*/) {
  try {
    OpenRequests& requests = open_requests();
    const std::lock_guard lock(requests.mutex);
    if (PendingDialogs* const owner = requests.close(request)) {
      const std::vector<std::filesystem::path> paths = to_paths(files);
      owner->imports_.insert(owner->imports_.end(), paths.begin(), paths.end());
    }
  } catch (const std::exception& e) {
    report(e);
  }
}

void PendingDialogs::on_export_chosen(void* request, const char* const* files, int /*filter*/) {
  try {
    OpenRequests& requests = open_requests();
    const std::lock_guard lock(requests.mutex);
    if (PendingDialogs* const owner = requests.close(request)) {
      std::vector<std::filesystem::path> paths = to_paths(files);
      if (!paths.empty()) {
        owner->export_path_ = std::move(paths.front());
      }
    }
  } catch (const std::exception& e) {
    report(e);
  }
}

std::vector<std::filesystem::path> PendingDialogs::take_imports() {
  const std::lock_guard lock(open_requests().mutex);
  return std::exchange(imports_, {});
}

std::optional<std::filesystem::path> PendingDialogs::take_export() {
  const std::lock_guard lock(open_requests().mutex);
  return std::exchange(export_path_, std::nullopt);
}

} // namespace spectrae::hosts::desktop
