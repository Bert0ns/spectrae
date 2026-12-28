#pragma once

#include "core/preset_catalog.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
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

// Why an export made no file, for the words the user sees.
enum class ExportFailure : std::uint8_t {
  Other,
  NothingLiked,
  Unreadable,
  TooLarge,
};

struct ExportResult {
  bool ok = false;
  ExportFailure failure = ExportFailure::Other; // Without meaning while `ok`.
  std::size_t presets_exported = 0;
  std::size_t presets_skipped = 0;
  std::size_t textures_exported = 0;
  std::string error; // For logs.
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
// previously imported presets and `existing_presets`. Another thread may set `cancel` to stop it
// early: the files and archives imported until then stay, whole and in the manifest. If the
// manifest cannot be written, nothing stays.
[[nodiscard]] ImportResult
import_preset_paths(const std::filesystem::path& imported_dir,
                    std::span<const std::filesystem::path> paths, const ImportLimits& limits = {},
                    std::span<const core::PresetMetadata> existing_presets = {},
                    const std::atomic<bool>* cancel = nullptr);

// Imports a single in-memory `.milk` or `.zip` payload (named `display_name`) into `imported_dir`.
[[nodiscard]] ImportResult
import_preset_bytes(const std::filesystem::path& imported_dir, std::string_view display_name,
                    std::span<const std::uint8_t> bytes, const ImportLimits& limits = {},
                    std::span<const core::PresetMetadata> existing_presets = {});

#if !defined(_WIN32)
// Closes its POSIX file descriptor. Negative holds none.
class OwnedFd {
public:
  OwnedFd() = default;
  explicit OwnedFd(int fd) : fd_(fd) {}
  ~OwnedFd();
  OwnedFd(OwnedFd&& other) noexcept : fd_(std::exchange(other.fd_, -1)) {}
  OwnedFd& operator=(OwnedFd&& other) noexcept {
    std::swap(fd_, other.fd_);
    return *this;
  }
  OwnedFd(const OwnedFd&) = delete;
  OwnedFd& operator=(const OwnedFd&) = delete;

  [[nodiscard]] int get() const {
    return fd_;
  }

private:
  int fd_ = -1;
};

struct ImportFile {
  OwnedFd fd;
  std::string name;
};

// import_preset_paths() for open files, each closed once read. The limits count for each file on
// its own. `cancel` also ends the wait for a provider that does not answer: its file is closed when
// it does.
[[nodiscard]] ImportResult
import_preset_fds(const std::filesystem::path& imported_dir, std::vector<ImportFile> files,
                  const ImportLimits& limits = {},
                  std::span<const core::PresetMetadata> existing_presets = {},
                  const std::atomic<bool>* cancel = nullptr);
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
// Exports all liked presets to an open file, and closes it. Once `closing` is set, a provider that
// does not take the data delays this by 2 seconds at most: the writing goes on without it.
[[nodiscard]] ExportResult
export_liked_to_fd(std::span<const core::PresetMetadata> presets,
                   std::span<const std::filesystem::path> texture_search_dirs, OwnedFd fd,
                   const ImportLimits& limits = {}, const std::atomic<bool>* closing = nullptr);
#endif

// Updates the `thumbnail` field of an imported preset in `imported_dir/manifest.json` atomically.
bool save_imported_thumbnail(const std::filesystem::path& imported_dir, std::string_view preset_id,
                             std::string_view thumbnail_rel_path);

// Loads imported presets from `imported_dir/manifest.json`, resolving relative paths against
// `imported_dir` and setting `imported = true`.
[[nodiscard]] std::vector<core::PresetMetadata>
load_imported_presets(const std::filesystem::path& imported_dir);

} // namespace spectrae::adapters::preset_manifest
