#pragma once

#include "adapters/preset_manifest/preset_import_export.hpp"
#include "app/director.hpp"
#include "core/preset_catalog.hpp"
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

namespace spectrae::hosts::desktop {

struct TransferReport {
  std::string message; // For the user.
  std::string error;   // For the log. Empty when nothing went wrong.
};

// Imports and exports visuals on a background thread, one after the other, so files never delay a
// frame. It holds no GL object and no director, so a run outlives both. Not thread-safe: use it
// from the render thread.
class VisualTransfers {
public:
  // Without `imported_dir` nothing is imported. `preferences` may be empty.
  VisualTransfers(std::filesystem::path imported_dir, std::filesystem::path preferences,
                  std::vector<std::filesystem::path> texture_dirs);
  // Cuts a running import short, keeping what it has imported, but finishes a running export: a cut
  // would leave half a file. Drops what has not started.
  ~VisualTransfers();

  VisualTransfers(const VisualTransfers&) = delete;
  VisualTransfers& operator=(const VisualTransfers&) = delete;
  VisualTransfers(VisualTransfers&&) = delete;
  VisualTransfers& operator=(VisualTransfers&&) = delete;

  // Files passed together are one import.
  void import_paths(std::vector<std::filesystem::path> paths);
  void export_to_path(std::filesystem::path path);
#if !defined(_WIN32)
  void import_files(std::vector<adapters::preset_manifest::ImportFile> files);
  void export_to_fd(adapters::preset_manifest::OwnedFd fd);
#endif

  // While true, the background thread owns the manifest of the imported visuals: save no thumbnail.
  [[nodiscard]] bool importing() const {
    return importing_;
  }

  // Call once per frame. Puts a finished import into the director's catalog, starts what is next,
  // and returns the result of what has finished.
  [[nodiscard]] std::optional<TransferReport> tick(app::Director& director, ui::Language language);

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
  };

  [[nodiscard]] Outcome run(const Job& job, Catalog catalog) const;
  void start_next(const app::Director& director);

  std::filesystem::path imported_dir_;
  std::filesystem::path preferences_;
  std::vector<std::filesystem::path> texture_dirs_;
  std::atomic<bool> cancel_{false};
  bool importing_ = false;
  std::deque<Job> pending_;
  std::future<Outcome> running_;
};

} // namespace spectrae::hosts::desktop
