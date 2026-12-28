#include "archive_reader.hpp"

#include "cancellation.hpp"
#include "core/json.hpp"
#include "import_validation.hpp"

#include <miniz.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace spectrae::adapters::preset_manifest {
namespace {

namespace fs = std::filesystem;

using core::find_field;
using core::JsonArray;
using core::JsonObject;
using core::JsonValue;
using core::parse_json;

} // namespace

std::vector<ArchiveEntry> read_archive(std::string_view zip_name,
                                       std::span<const std::uint8_t> zip_bytes,
                                       const ImportLimits& limits, const std::atomic<bool>* cancel,
                                       std::size_t& total_bytes, ImportResult& result) {
  if (zip_bytes.empty() || zip_bytes.size() > limits.max_zip_bytes) {
    ++result.failed;
    result.errors.push_back(std::string(zip_name) + ": invalid ZIP size");
    return {};
  }

  struct ZipGuard {
    mz_zip_archive zip{};
    bool open = false;
    ~ZipGuard() {
      if (open) {
        mz_zip_reader_end(&zip);
      }
    }
  } guard;

  if (!mz_zip_reader_init_mem(&guard.zip, zip_bytes.data(), zip_bytes.size(), 0)) {
    ++result.failed;
    result.errors.push_back(std::string(zip_name) + ": corrupt or unreadable ZIP");
    return {};
  }
  guard.open = true;

  const mz_uint num_files = mz_zip_reader_get_num_files(&guard.zip);
  if (num_files == 0U) {
    ++result.failed;
    result.errors.push_back(std::string(zip_name) + ": empty ZIP archive");
    return {};
  }
  if (num_files > limits.max_entries) {
    ++result.failed;
    result.errors.push_back(std::string(zip_name) + ": too many entries in ZIP");
    return {};
  }

  std::vector<ArchiveEntry> extracted;
  for (mz_uint i = 0; i < num_files; ++i) {
    if (is_set(cancel)) {
      return {};
    }
    mz_zip_archive_file_stat stat{};
    if (!mz_zip_reader_file_stat(&guard.zip, i, &stat)) {
      ++result.failed;
      result.errors.push_back(std::string(zip_name) + ": unreadable ZIP entry");
      continue;
    }

    const std::string_view raw_name(stat.m_filename);
    const bool is_dir = mz_zip_reader_is_file_a_directory(&guard.zip, i) != 0;
    const auto norm = validate_entry_path(raw_name, limits.max_filename_len);
    if (!norm) {
      ++result.failed;
      result.errors.push_back(std::string(raw_name) + ": unsafe path");
      continue;
    }
    if (is_macos_metadata_path(*norm)) {
      continue;
    }

    // Check Unix file mode bits in external_attr for symlinks and special files.
    const std::uint32_t unix_mode = (stat.m_external_attr >> 16U) & 0xFFFFU;
    const std::uint32_t file_type = unix_mode & 0xF000U;
    if (file_type == 0xA000U) {
      ++result.failed;
      result.errors.push_back(*norm + ": symlinks are not allowed");
      continue;
    }
    if (file_type == 0x1000U || file_type == 0x2000U || file_type == 0x6000U ||
        file_type == 0xC000U) {
      ++result.failed;
      result.errors.push_back(*norm + ": special files are not allowed");
      continue;
    }
    if (is_dir) {
      continue;
    }

    const fs::path entry_path(*norm);
    const std::string ext = to_lower_ascii(entry_path.extension().string());
    ArchiveEntry::Kind kind = ArchiveEntry::Kind::Milk;
    if (is_milk_extension(ext)) {
      kind = ArchiveEntry::Kind::Milk;
    } else if (is_projectm_texture_extension(ext)) {
      kind = ArchiveEntry::Kind::Texture;
    } else if (to_lower_ascii(*norm) == "manifest.json") {
      kind = ArchiveEntry::Kind::Manifest;
    } else {
      ++result.failed;
      result.errors.push_back(*norm + ": unsupported file type");
      continue;
    }

    // Pre-check declared uncompressed size before allocating or decompressing.
    if (stat.m_uncomp_size > limits.max_file_bytes ||
        stat.m_uncomp_size > limits.max_total_bytes - total_bytes) {
      ++result.failed;
      result.errors.push_back(*norm + ": exceeds uncompressed size limit");
      continue;
    }

    // Stream-extract with a hard byte limit to stop zip bombs with forged headers.
    mz_zip_reader_extract_iter_state* iter = mz_zip_reader_extract_iter_new(&guard.zip, i, 0);
    if (iter == nullptr) {
      ++result.failed;
      result.errors.push_back(*norm + ": failed to initialize extraction");
      continue;
    }

    std::vector<std::uint8_t> buf;
    buf.reserve(static_cast<std::size_t>(std::min<mz_uint64>(stat.m_uncomp_size, 65536U)));
    std::array<std::uint8_t, 16384> chunk{};
    bool limit_exceeded = false;
    for (;;) {
      const std::size_t n = mz_zip_reader_extract_iter_read(iter, chunk.data(), chunk.size());
      if (n == 0U) {
        break;
      }
      if (buf.size() + n > limits.max_file_bytes ||
          total_bytes + buf.size() + n > limits.max_total_bytes) {
        limit_exceeded = true;
        break;
      }
      buf.insert(buf.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(n));
    }
    const mz_bool iter_ok = mz_zip_reader_extract_iter_free(iter);
    if (limit_exceeded) {
      ++result.failed;
      result.errors.push_back(*norm + ": exceeded uncompressed size limit (zip bomb)");
      continue;
    }
    if (!iter_ok) {
      ++result.failed;
      result.errors.push_back(*norm + ": corrupted compressed data");
      continue;
    }

    total_bytes += buf.size();
    extracted.push_back(ArchiveEntry{kind, *norm, std::move(buf)});
  }
  return extracted;
}

std::map<std::string, ZipManifestMeta, std::less<>>
parse_exported_zip_manifest(std::span<const std::uint8_t> bytes) {
  std::map<std::string, ZipManifestMeta, std::less<>> map;
  const std::string_view text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
  const auto root = parse_json(text);
  if (!root || !root->is_object()) {
    return map;
  }
  const auto& root_obj = std::get<JsonObject>(root->data);
  bool from_spectrae_export = false;
  if (const JsonValue* gen = find_field(root_obj, "generated_by");
      gen != nullptr && gen->is_string()) {
    from_spectrae_export = (std::get<std::string>(gen->data) == "spectrae_export");
  }
  const JsonValue* presets_val = find_field(root_obj, "presets");
  if (presets_val == nullptr || !presets_val->is_array()) {
    return map;
  }
  for (const JsonValue& item : std::get<JsonArray>(presets_val->data)) {
    if (!item.is_object()) {
      continue;
    }
    const auto& obj = std::get<JsonObject>(item.data);
    const JsonValue* path_val = find_field(obj, "path");
    if (path_val == nullptr || !path_val->is_string()) {
      continue;
    }
    std::string path = std::get<std::string>(path_val->data);
    std::replace(path.begin(), path.end(), '\\', '/');
    ZipManifestMeta meta;
    meta.favorite = from_spectrae_export;
    if (const JsonValue* name_val = find_field(obj, "name");
        name_val != nullptr && name_val->is_string()) {
      meta.name = std::get<std::string>(name_val->data);
    }
    if (const JsonValue* author_val = find_field(obj, "author");
        author_val != nullptr && author_val->is_string()) {
      meta.author = std::get<std::string>(author_val->data);
    }
    if (const JsonValue* fav_val = find_field(obj, "favorite");
        fav_val != nullptr && fav_val->is_bool()) {
      meta.favorite = std::get<bool>(fav_val->data);
    }
    if (!path.empty()) {
      map[std::move(path)] = std::move(meta);
    }
  }
  return map;
}

} // namespace spectrae::adapters::preset_manifest
