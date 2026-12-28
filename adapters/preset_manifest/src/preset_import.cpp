#include "adapters/preset_manifest/preset_import_export.hpp"
#include "archive_reader.hpp"
#include "cancellation.hpp"
#include "core/preset_catalog.hpp"
#include "fd_io.hpp"
#include "file_io.hpp"
#include "import_validation.hpp"
#include "imported_manifest.hpp"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace spectrae::adapters::preset_manifest {
namespace {

namespace fs = std::filesystem;

std::size_t max_bytes_of(const fs::path& name, const ImportLimits& limits) {
  return is_zip_extension(to_lower_ascii(name.extension().string())) ? limits.max_zip_bytes
                                                                     : limits.max_file_bytes;
}

class ImportSession {
public:
  ImportSession(const fs::path& imported_dir, const ImportLimits& limits,
                std::span<const core::PresetMetadata> existing_presets,
                const std::atomic<bool>* cancel)
      : imported_dir_(imported_dir), limits_(limits), cancel_(cancel),
        records_(read_imported_manifest(imported_dir)), stored_records_(records_.size()) {
    for (const ImportedRecord& r : records_) {
      if (!r.sha256.empty()) {
        seen_hashes_.emplace(r.sha256, r.id);
      }
      seen_ids_.insert(r.id);
    }
    for (const core::PresetMetadata& preset : existing_presets) {
      if (is_set(cancel_)) {
        return; // Nothing is imported any more, so no duplicate gets through.
      }
      if (preset.imported || preset.path.empty()) {
        continue;
      }
      std::string err;
      if (const auto bytes =
              read_file_bounded(fs::path(preset.path), limits_.max_file_bytes, err)) {
        seen_hashes_.try_emplace(sha256_hex(*bytes), preset.id);
      }
    }
  }

  // Nothing that is not in the manifest stays behind, whatever ends the import.
  ~ImportSession() {
    roll_back();
  }
  ImportSession(const ImportSession&) = delete;
  ImportSession& operator=(const ImportSession&) = delete;

  void add_milk(std::string_view display_name, std::span<const std::uint8_t> bytes,
                const ZipManifestMeta* manifest_meta, ImportResult& result) {
    if (bytes.size() > limits_.max_file_bytes) {
      ++result.failed;
      result.errors.push_back(std::string(display_name) + ": exceeds file size limit");
      return;
    }
    if (!is_valid_milk_content(bytes)) {
      ++result.failed;
      result.errors.push_back(std::string(display_name) + ": invalid preset content");
      return;
    }
    const std::string hash = sha256_hex(bytes);
    if (const auto it = seen_hashes_.find(hash); it != seen_hashes_.end()) {
      ++result.duplicates;
      if (manifest_meta != nullptr && manifest_meta->favorite) {
        result.favorite_ids.push_back(it->second);
      }
      return;
    }

    const fs::path p(display_name);
    const std::string raw_stem = p.stem().string();
    const std::string ascii_stem = sanitize_ascii_stem(raw_stem, 55U);
    const std::string hash8 = hash.substr(0, 8);
    std::string unique_stem = ascii_stem + "_" + hash8;
    std::string id = "imported/" + unique_stem;
    for (int suffix = 2; seen_ids_.contains(id); ++suffix) {
      unique_stem = ascii_stem + "_" + hash8 + "_" + std::to_string(suffix);
      id = "imported/" + unique_stem;
    }
    const std::string rel_path = "presets/" + unique_stem + ".milk";

    if (!write_new(imported_dir_ / fs::path(rel_path), bytes)) {
      ++result.failed;
      result.errors.push_back(std::string(display_name) + ": failed to write preset file");
      return;
    }

    std::string title;
    std::string author;
    if (manifest_meta != nullptr && !manifest_meta->name.empty()) {
      title = manifest_meta->name;
      author = manifest_meta->author;
    } else {
      core::PresetName parsed = core::split_preset_name(raw_stem);
      title = parsed.title.empty() ? ascii_stem : std::move(parsed.title);
      author = std::move(parsed.author);
    }

    const bool favorite = manifest_meta != nullptr && manifest_meta->favorite;
    records_.push_back(ImportedRecord{
        .id = id,
        .name = std::move(title),
        .author = std::move(author),
        .path = rel_path,
        .sha256 = hash,
        .thumbnail = {},
        .favorite = favorite,
    });
    seen_hashes_.emplace(hash, id);
    seen_ids_.insert(id);
    if (favorite) {
      result.favorite_ids.push_back(id);
    }
    dirty_ = true;
    ++result.added;
  }

  void add_texture(std::string_view filename, std::span<const std::uint8_t> bytes,
                   ImportResult& result) {
    if (bytes.empty() || bytes.size() > limits_.max_file_bytes) {
      ++result.failed;
      result.errors.push_back(std::string(filename) + ": invalid texture size");
      return;
    }
    const fs::path p(filename);
    const std::string ext = to_lower_ascii(p.extension().string());
    if (!is_projectm_texture_extension(ext)) {
      ++result.failed;
      result.errors.push_back(std::string(filename) + ": unsupported texture extension");
      return;
    }
    const std::string stem = sanitize_ascii_stem(p.stem().string(), 64U);
    const fs::path dest = imported_dir_ / "textures" / (stem + ext);
    if (!write_new(dest, bytes)) {
      ++result.failed;
      result.errors.push_back(std::string(filename) + ": failed to write texture");
      return;
    }
    ++result.textures_added;
  }

  void import_zip_bytes(std::string_view zip_name, std::span<const std::uint8_t> zip_bytes,
                        ImportResult& result) {
    const std::vector<ArchiveEntry> extracted =
        read_archive(zip_name, zip_bytes, limits_, cancel_, total_bytes_, result);
    std::map<std::string, ZipManifestMeta, std::less<>> zip_manifest;
    for (const ArchiveEntry& e : extracted) {
      if (e.kind == ArchiveEntry::Kind::Manifest) {
        zip_manifest = parse_exported_zip_manifest(e.data);
        break;
      }
    }

    // Not cancelled from here on: a visual must not end up in the manifest without its textures.
    for (const ArchiveEntry& e : extracted) {
      if (e.kind == ArchiveEntry::Kind::Milk) {
        const auto it = zip_manifest.find(e.normalized_path);
        const ZipManifestMeta* meta = it != zip_manifest.end() ? &it->second : nullptr;
        add_milk(fs::path(e.normalized_path).filename().string(), e.data, meta, result);
      } else if (e.kind == ArchiveEntry::Kind::Texture) {
        add_texture(fs::path(e.normalized_path).filename().string(), e.data, result);
      }
    }
  }

  void import_bytes(std::string_view display_name, std::span<const std::uint8_t> bytes,
                    ImportResult& result) {
    const std::string ext = to_lower_ascii(fs::path(display_name).extension().string());
    if (is_zip_extension(ext)) {
      import_zip_bytes(display_name, bytes, result);
      return;
    }
    if (is_milk_extension(ext)) {
      if (bytes.size() > limits_.max_total_bytes - total_bytes_) {
        ++result.failed;
        result.errors.push_back(std::string(display_name) + ": exceeds total size limit");
        return;
      }
      total_bytes_ += bytes.size();
      add_milk(display_name, bytes, nullptr, result);
      return;
    }
    ++result.failed;
    result.errors.push_back(std::string(display_name) + ": unsupported file type");
  }

  // The files after this count towards a total size limit of their own.
  void start_new_total() {
    total_bytes_ = 0;
  }

  // Publishes the import: the files first, so nobody reads a manifest whose files are not there. If
  // that fails, nothing of it stays, and `result` says so.
  void commit(ImportResult& result) {
    if (put_replacements() && (!dirty_ || write_imported_manifest(imported_dir_, records_))) {
      uncommitted_.clear();
      for (const auto& [path, backup] : std::exchange(backups_, {})) {
        std::error_code ec;
        fs::remove(backup, ec);
      }
      return;
    }
    roll_back();
    result.errors.push_back("failed to publish the import");
    result.failed += std::max<std::size_t>(std::exchange(result.added, 0U), 1U);
    result.textures_added = 0;
    std::erase_if(result.favorite_ids, [this](const std::string& id) {
      return std::any_of(records_.begin() + static_cast<std::ptrdiff_t>(stored_records_),
                         records_.end(), [&id](const ImportedRecord& r) { return r.id == id; });
    });
  }

private:
  // A file that is there already keeps its content until commit().
  bool write_new(const fs::path& path, std::span<const std::uint8_t> bytes) {
    fs::path target = path;
    std::error_code ec;
    if (fs::exists(path, ec)) {
      target += ".new";
    }
    if (!write_file_atomic(target, bytes)) {
      return false;
    }
    uncommitted_.push_back(target);
    if (target != path) {
      replacements_[path] = target;
    }
    return true;
  }

  // Puts the staged files in place of the old ones, and keeps a copy of those.
  bool put_replacements() {
    for (const auto& [path, staged] : replacements_) {
      fs::path backup = path;
      backup += ".bak";
      std::error_code ec;
      fs::copy_file(path, backup, fs::copy_options::overwrite_existing, ec);
      if (ec) {
        uncommitted_.push_back(backup); // Not whole.
        return false;
      }
      backups_.emplace_back(path, backup);
      fs::rename(staged, path, ec);
      if (ec) {
        return false;
      }
    }
    return true;
  }

  void roll_back() {
    std::error_code ec;
    for (const auto& [path, backup] : backups_) {
      fs::rename(backup, path, ec);
    }
    backups_.clear();
    for (const fs::path& path : uncommitted_) {
      fs::remove(path, ec);
    }
    uncommitted_.clear();
  }

  fs::path imported_dir_;
  ImportLimits limits_;
  const std::atomic<bool>* cancel_;
  std::vector<ImportedRecord> records_;
  std::size_t stored_records_;                // How many of them were there before this import.
  std::vector<fs::path> uncommitted_;         // New files that the manifest does not cover yet.
  std::map<fs::path, fs::path> replacements_; // Each existing file, and the new one to put there.
  std::vector<std::pair<fs::path, fs::path>> backups_; // Each replaced file, and its old content.
  std::map<std::string, std::string, std::less<>> seen_hashes_;
  std::set<std::string, std::less<>> seen_ids_;
  std::size_t total_bytes_ = 0;
  bool dirty_ = false;
};

} // namespace

ImportResult import_preset_paths(const fs::path& imported_dir, std::span<const fs::path> paths,
                                 const ImportLimits& limits,
                                 std::span<const core::PresetMetadata> existing_presets,
                                 const std::atomic<bool>* cancel) {
  ImportResult result;
  if (paths.empty()) {
    return result;
  }
  if (paths.size() > limits.max_entries) {
    result.failed = paths.size();
    result.errors.push_back("too many files selected");
    return result;
  }

  ImportSession session(imported_dir, limits, existing_presets, cancel);
  for (const fs::path& path : paths) {
    if (is_set(cancel)) {
      break;
    }
    const std::string display = path.filename().string();
    std::string err;
    const auto bytes = read_file_bounded(path, max_bytes_of(path, limits), err);
    if (!bytes) {
      ++result.failed;
      result.errors.push_back(display + ": " + err);
      continue;
    }
    session.import_bytes(display, *bytes, result);
  }
  session.commit(result);
  return result;
}

ImportResult import_preset_bytes(const fs::path& imported_dir, std::string_view display_name,
                                 std::span<const std::uint8_t> bytes, const ImportLimits& limits,
                                 std::span<const core::PresetMetadata> existing_presets) {
  ImportResult result;
  ImportSession session(imported_dir, limits, existing_presets, nullptr);
  session.import_bytes(display_name, bytes, result);
  session.commit(result);
  return result;
}

#if !defined(_WIN32)
ImportResult import_preset_fds(const fs::path& imported_dir, std::vector<ImportFile> files,
                               const ImportLimits& limits,
                               std::span<const core::PresetMetadata> existing_presets,
                               const std::atomic<bool>* cancel) {
  ImportResult result;
  ImportSession session(imported_dir, limits, existing_presets, cancel);
  for (ImportFile& file : files) {
    const auto content = read_fd_apart(std::move(file.fd), max_bytes_of(file.name, limits), cancel);
    if (is_set(cancel) || !content) {
      break;
    }
    if (!content->bytes) {
      ++result.failed;
      result.errors.push_back(file.name + ": " + content->error);
      continue;
    }
    session.start_new_total();
    session.import_bytes(file.name, *content->bytes, result);
  }
  session.commit(result);
  return result;
}
#endif

} // namespace spectrae::adapters::preset_manifest
