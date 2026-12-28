#include "hosts/desktop/visual_transfers.hpp"

#include "hosts/desktop/transfer_message.hpp"

#include <chrono>
#include <exception>
#include <memory>
#include <system_error>
#include <utility>

namespace spectrae::hosts::desktop {

using adapters::preset_manifest::ExportResult;
using adapters::preset_manifest::ImportResult;

VisualTransfers::VisualTransfers(std::filesystem::path imported_dir, PreferencesKeeper& preferences,
                                 std::vector<std::filesystem::path> texture_dirs)
    : imported_dir_(std::move(imported_dir)), preferences_(preferences),
      texture_dirs_(std::move(texture_dirs)) {}

VisualTransfers::~VisualTransfers() {
  cancel_ = true;
  if (running_.valid()) {
    running_.wait();
  }
  for (const Job& job : pending_) {
    if (std::holds_alternative<ExportResult>(job.failed)) {
      (void)run(job, job.catalog); // Nobody is left to tell.
    }
  }
}

void VisualTransfers::import_paths(std::vector<std::filesystem::path> paths) {
  if (paths.empty() || imported_dir_.empty()) {
    return;
  }
  ImportResult failed;
  failed.failed = paths.size();
  pending_.push_back({[this, paths = std::move(paths)](Catalog presets) {
                        return adapters::preset_manifest::import_preset_paths(
                            imported_dir_, paths, {}, presets, &cancel_);
                      },
                      std::move(failed),
                      {}});
}

void VisualTransfers::export_to_path(std::filesystem::path path,
                                     std::vector<core::PresetMetadata> catalog) {
  pending_.push_back({[this, path = std::move(path)](Catalog presets) {
                        return adapters::preset_manifest::export_liked_to_file(presets,
                                                                               texture_dirs_, path);
                      },
                      ExportResult{}, std::move(catalog)});
}

#if !defined(_WIN32)
// std::function needs a copyable callable, hence the shared pointers.
void VisualTransfers::import_files(std::vector<adapters::preset_manifest::ImportFile> files) {
  if (files.empty() || imported_dir_.empty()) {
    return;
  }
  ImportResult failed;
  failed.failed = files.size();
  auto shared =
      std::make_shared<std::vector<adapters::preset_manifest::ImportFile>>(std::move(files));
  pending_.push_back({[this, shared = std::move(shared)](Catalog presets) {
                        return adapters::preset_manifest::import_preset_fds(
                            imported_dir_, std::move(*shared), {}, presets, &cancel_);
                      },
                      std::move(failed),
                      {}});
}

void VisualTransfers::export_to_fd(adapters::preset_manifest::OwnedFd fd,
                                   std::vector<core::PresetMetadata> catalog) {
  auto shared = std::make_shared<adapters::preset_manifest::OwnedFd>(std::move(fd));
  pending_.push_back({[this, shared = std::move(shared)](Catalog presets) {
                        return adapters::preset_manifest::export_liked_to_fd(
                            presets, texture_dirs_, std::move(*shared), {}, &cancel_);
                      },
                      ExportResult{}, std::move(catalog)});
}
#endif

VisualTransfers::Outcome VisualTransfers::run(const Job& job, Catalog catalog) {
  try {
    Outcome outcome{.result = job.run(catalog), .imported = {}, .error = {}};
    if (const auto* exported = std::get_if<ExportResult>(&outcome.result)) {
      outcome.error = exported->error;
    } else {
      // With the likes and hidden visuals an earlier import of the same files left behind.
      outcome.imported =
          preferences_.with_stored(adapters::preset_manifest::load_imported_presets(imported_dir_));
    }
    return outcome;
  } catch (const std::exception& e) {
    return {.result = job.failed, .imported = {}, .error = e.what()};
  }
}

void VisualTransfers::start_next(const app::Director& director) {
  auto job = std::make_shared<const Job>(std::move(pending_.front()));
  pending_.pop_front();
  importing_ = std::holds_alternative<ImportResult>(job->failed);
  try {
    running_ = std::async(std::launch::async, [this, job, catalog = director.catalog().presets()] {
      return run(*job, catalog);
    });
  } catch (const std::system_error& e) { // No thread available.
    std::promise<Outcome> failed;
    failed.set_value({.result = job->failed, .imported = {}, .error = e.what()});
    running_ = failed.get_future();
  }
}

std::optional<TransferReport> VisualTransfers::tick(app::Director& director,
                                                    ui::Language language) {
  std::optional<TransferReport> report;
  if (running_.valid()) {
    if (running_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
      return report;
    }
    Outcome outcome = running_.get();
    importing_ = false;
    if (const auto* imported = std::get_if<ImportResult>(&outcome.result)) {
      director.add_imported(std::move(outcome.imported));
      director.like(imported->favorite_ids);
      report = {import_message(*imported, language), std::move(outcome.error)};
    } else {
      report = {export_message(std::get<ExportResult>(outcome.result), language),
                std::move(outcome.error)};
    }
  }
  if (!pending_.empty()) {
    start_next(director);
  }
  return report;
}

} // namespace spectrae::hosts::desktop
