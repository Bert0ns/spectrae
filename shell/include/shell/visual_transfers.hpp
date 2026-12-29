#pragma once

#include "adapters/preset_manifest/preset_import_export.hpp"
#include "app/user_library.hpp"
#include "core/preset_catalog.hpp"
#include "shell/preferences_keeper.hpp"
#include "ui/language.hpp"

#include <atomic>
#include <deque>
#include <filesystem>
#include <functional>
#include <future>
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <vector>

namespace spectrae::shell {

struct TransferReport {
  std::string message; // For the user.
  std::string error;   // For the log. Empty when nothing went wrong.
};

// Imports and exports visuals on a background thread, one after the other, so files never delay a
// frame. It holds no GL object and no session, so a run outlives both. Not thread-safe: use it
// from the render thread.
class VisualTransfers {
public:
  // Without `imported_dir` nothing is imported. `preferences` must outlive this.
  VisualTransfers(std::filesystem::path imported_dir, PreferencesKeeper& preferences,
                  std::vector<std::filesystem::path> texture_dirs);
  // Cuts a running import short, keeping what it has imported, and drops those that wait. Finishes
  // every export: the file exists since the user chose it, and would stay empty or half written.
  ~VisualTransfers();

  VisualTransfers(const VisualTransfers&) = delete;
  VisualTransfers& operator=(const VisualTransfers&) = delete;
  VisualTransfers(VisualTransfers&&) = delete;
  VisualTransfers& operator=(VisualTransfers&&) = delete;

  // Files passed together are one import.
  void import_paths(std::vector<std::filesystem::path> paths);
  // `catalog` is what to export if the app closes before the export starts. Else it exports the
  // catalog of that moment, with the visuals of the imports before it.
  void export_to_path(std::filesystem::path path, std::vector<core::PresetMetadata> catalog);
#if !defined(_WIN32)
  void import_files(std::vector<adapters::preset_manifest::ImportFile> files);
  void export_to_fd(adapters::preset_manifest::OwnedFd fd,
                    std::vector<core::PresetMetadata> catalog);
#endif

  // While true, the background thread owns the manifest of the imported visuals: save no thumbnail.
  [[nodiscard]] bool importing() const {
    return importing_;
  }

  // Call once per frame. Puts a finished import into the catalog, starts what is next,
  // and returns the result of what has finished.
  [[nodiscard]] std::optional<TransferReport> tick(app::UserLibrary& library,
                                                   ui::Language language);

private:
  using Catalog = std::span<const core::PresetMetadata>;
  using Result = std::variant<adapters::preset_manifest::ImportResult,
                              adapters::preset_manifest::ExportResult>;
  struct Outcome {
    Result result;
    std::vector<core::PresetMetadata> imported; // All of them, after an import.
    std::string error;
  };
  struct Job {
    std::function<Result(Catalog)> run;
    Result failed; // The result when `run` throws or no thread is available.
    std::vector<core::PresetMetadata> catalog; // Only of an export.
  };

  [[nodiscard]] Outcome run(const Job& job, Catalog catalog);
  void start_next(const app::UserLibrary& library);

  std::filesystem::path imported_dir_;
  PreferencesKeeper& preferences_;
  std::vector<std::filesystem::path> texture_dirs_;
  std::atomic<bool> cancel_{false};
  bool importing_ = false;
  std::deque<Job> pending_;
  std::future<Outcome> running_;
};

} // namespace spectrae::shell
