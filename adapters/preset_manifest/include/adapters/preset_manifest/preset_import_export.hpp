#pragma once

#include "core/preset_catalog.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace spectrae::adapters::preset_manifest {

struct ImportLimits {
  std::size_t max_file_bytes = std::size_t{2} * 1024U * 1024U;   // 2 MiB per file
  std::size_t max_total_bytes = std::size_t{32} * 1024U * 1024U; // 32 MiB total uncompressed
  std::size_t max_zip_bytes = std::size_t{32} * 1024U * 1024U;   // 32 MiB raw ZIP size
  std::size_t max_entries = 500U;                                // Max files in one import
  std::size_t max_filename_len = 128U;
};

struct ImportResult {
  std::size_t added = 0;
  std::size_t duplicates = 0;
  std::size_t failed = 0;
  std::size_t textures_added = 0;
  std::vector<std::string> favorite_ids;
  std::vector<std::string> errors;
};

struct ExportResult {
  bool ok = false;
  std::size_t presets_exported = 0;
  std::size_t presets_skipped = 0;
  std::size_t textures_exported = 0;
  std::string error;
};

// Lowercase 64-character SHA-256 hex digest.
[[nodiscard]] std::string sha256_hex(std::span<const std::uint8_t> data);

// True if `extension` (with leading dot, any case) is an image format projectM reads.
[[nodiscard]] bool is_projectm_texture_extension(std::string_view extension);

// Produces a portable ASCII stem with only [A-Za-z0-9._-].
[[nodiscard]] std::string sanitize_ascii_stem(std::string_view raw, std::size_t max_len = 55);

// Extracts custom texture sampler stems (lowercase) referenced in MilkDrop preset text.
[[nodiscard]] std::vector<std::string> extract_texture_references(std::string_view milk_text);

// Imports one or more `.milk` files or `.zip` archives from disk into `imported_dir`,
// validating all inputs as hostile and deduplicating by SHA-256 content hash against both
// previously imported presets and `existing_presets`.
[[nodiscard]] ImportResult
import_preset_paths(const std::filesystem::path& imported_dir,
                    std::span<const std::filesystem::path> paths, const ImportLimits& limits = {},
                    std::span<const core::PresetMetadata> existing_presets = {});

// Imports a single in-memory `.milk` or `.zip` payload (named `display_name`) into `imported_dir`.
[[nodiscard]] ImportResult
import_preset_bytes(const std::filesystem::path& imported_dir, std::string_view display_name,
                    std::span<const std::uint8_t> bytes, const ImportLimits& limits = {},
                    std::span<const core::PresetMetadata> existing_presets = {});

#if !defined(_WIN32)
// Reads from a POSIX file descriptor (taking ownership and always closing it) up to
// `limits.max_zip_bytes` and imports it into `imported_dir`.
[[nodiscard]] ImportResult
import_preset_fd(const std::filesystem::path& imported_dir, int fd, std::string_view display_name,
                 const ImportLimits& limits = {},
                 std::span<const core::PresetMetadata> existing_presets = {});
#endif

// Exports all liked, non-banned, non-blocked presets and their referenced textures into a `.zip`
// byte buffer with a v1 `manifest.json` preserving names and authors, enforcing `limits` so the
// resulting archive can always be re-imported.
[[nodiscard]] ExportResult
export_liked_to_bytes(std::span<const core::PresetMetadata> presets,
                      std::span<const std::filesystem::path> texture_search_dirs,
                      std::vector<std::uint8_t>& out_zip, const ImportLimits& limits = {});

// Exports all liked presets to `output_zip_path` atomically (via temp file + rename).
[[nodiscard]] ExportResult
export_liked_to_file(std::span<const core::PresetMetadata> presets,
                     std::span<const std::filesystem::path> texture_search_dirs,
                     const std::filesystem::path& output_zip_path, const ImportLimits& limits = {});

#if !defined(_WIN32)
// Exports all liked presets to a POSIX file descriptor (taking ownership and always closing it).
[[nodiscard]] ExportResult
export_liked_to_fd(std::span<const core::PresetMetadata> presets,
                   std::span<const std::filesystem::path> texture_search_dirs, int fd,
                   const ImportLimits& limits = {});
#endif

// Updates the `thumbnail` field of an imported preset in `imported_dir/manifest.json` atomically.
bool save_imported_thumbnail(const std::filesystem::path& imported_dir, std::string_view preset_id,
                             std::string_view thumbnail_rel_path);

// Loads imported presets from `imported_dir/manifest.json`, resolving relative paths against
// `imported_dir` and setting `imported = true`.
[[nodiscard]] std::vector<core::PresetMetadata>
load_imported_presets(const std::filesystem::path& imported_dir);

// Formats a single user-facing status message for an import result.
// Example: "Added 12 visuals. 2 could not be read"
[[nodiscard]] std::string format_import_message(const ImportResult& result);

// Formats a single user-facing status message for an export result.
[[nodiscard]] std::string format_export_message(const ExportResult& result);

} // namespace spectrae::adapters::preset_manifest
