#pragma once

#include "adapters/preset_manifest/preset_import_export.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace spectrae::adapters::preset_manifest {

struct ArchiveEntry {
  enum class Kind : std::uint8_t { Milk, Texture, Manifest };
  Kind kind = Kind::Milk;
  std::string normalized_path;
  std::vector<std::uint8_t> data;
};

// Extracts the presets, textures, and manifest of a ZIP into memory, treating it as hostile. Adds
// what it refuses to `result`, and the extracted bytes to `total_bytes`, which counts towards
// `limits.max_total_bytes`. Empty if the archive cannot be read or `cancel` was set.
[[nodiscard]] std::vector<ArchiveEntry>
read_archive(std::string_view zip_name, std::span<const std::uint8_t> zip_bytes,
             const ImportLimits& limits, const std::atomic<bool>* cancel, std::size_t& total_bytes,
             ImportResult& result);

// What an archive's manifest says about one of its presets.
struct ZipManifestMeta {
  std::string name;
  std::string author;
  bool favorite = false;
};

// By path in the archive. Empty if the manifest is damaged. Presets of an archive that Spectrae
// exported are liked unless it says otherwise.
[[nodiscard]] std::map<std::string, ZipManifestMeta, std::less<>>
parse_exported_zip_manifest(std::span<const std::uint8_t> bytes);

} // namespace spectrae::adapters::preset_manifest
