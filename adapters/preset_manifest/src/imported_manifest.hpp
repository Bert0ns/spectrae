#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace spectrae::adapters::preset_manifest {

// One preset in `imported_dir/manifest.json`.
struct ImportedRecord {
  std::string id;
  std::string name;
  std::string author;
  std::string path; // Relative to imported_dir, forward slashes.
  std::string sha256;
  std::string thumbnail;
  bool favorite = false;
};

// Skips damaged and unsafe entries. Empty if the manifest is missing or cannot be read.
[[nodiscard]] std::vector<ImportedRecord>
read_imported_manifest(const std::filesystem::path& imported_dir);

// Replaces the manifest atomically.
[[nodiscard]] bool write_imported_manifest(const std::filesystem::path& imported_dir,
                                           const std::vector<ImportedRecord>& records);

} // namespace spectrae::adapters::preset_manifest
