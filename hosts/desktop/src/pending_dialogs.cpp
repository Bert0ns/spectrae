#include "hosts/desktop/pending_dialogs.hpp"

#include <exception>
#include <iostream>
#include <mutex>
#include <string>
#include <utility>

namespace spectrae::hosts::desktop {

struct PendingDialogs::Results {
  std::mutex mutex;
  std::vector<std::filesystem::path> imports;
  std::optional<std::filesystem::path> export_path;
};

namespace {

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

PendingDialogs::PendingDialogs() : results_(std::make_shared<Results>()) {}

void* PendingDialogs::new_callback_data() const {
  return std::make_unique<std::shared_ptr<Results>>(results_).release();
}

void PendingDialogs::on_import_chosen(void* callback_data, const char* const* files,
                                      int /*filter*/) {
  const std::unique_ptr<std::shared_ptr<Results>> data(
      static_cast<std::shared_ptr<Results>*>(callback_data));
  try {
    const std::vector<std::filesystem::path> paths = to_paths(files);
    Results& results = **data;
    const std::lock_guard lock(results.mutex);
    results.imports.insert(results.imports.end(), paths.begin(), paths.end());
  } catch (const std::exception& e) {
    report(e);
  }
}

void PendingDialogs::on_export_chosen(void* callback_data, const char* const* files,
                                      int /*filter*/) {
  const std::unique_ptr<std::shared_ptr<Results>> data(
      static_cast<std::shared_ptr<Results>*>(callback_data));
  try {
    std::vector<std::filesystem::path> paths = to_paths(files);
    if (paths.empty()) {
      return;
    }
    Results& results = **data;
    const std::lock_guard lock(results.mutex);
    results.export_path = std::move(paths.front());
  } catch (const std::exception& e) {
    report(e);
  }
}

std::vector<std::filesystem::path> PendingDialogs::take_imports() {
  const std::lock_guard lock(results_->mutex);
  return std::exchange(results_->imports, {});
}

std::optional<std::filesystem::path> PendingDialogs::take_export() {
  const std::lock_guard lock(results_->mutex);
  return std::exchange(results_->export_path, std::nullopt);
}

} // namespace spectrae::hosts::desktop
