#include "adapters/preset_manifest/preset_import_export.hpp"
#include "core/json.hpp"
#include "core/preset_catalog.hpp"
#include "core/texture_references.hpp"
#include "fd_io.hpp"
#include "file_io.hpp"
#include "import_validation.hpp"

#include <miniz.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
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

using core::json_escape;

} // namespace

std::vector<std::string> extract_texture_references(std::string_view milk_text) {
  return core::extract_texture_references(milk_text);
}

ExportResult export_liked_to_bytes(std::span<const core::PresetMetadata> presets,
                                   std::span<const fs::path> texture_search_dirs,
                                   std::vector<std::uint8_t>& out_zip, const ImportLimits& limits) {
  ExportResult result;
  out_zip.clear();

  std::vector<const core::PresetMetadata*> liked;
  for (const core::PresetMetadata& preset : presets) {
    if (preset.favorite && !preset.banned && !preset.built_in &&
        preset.tier != core::PresetTier::Blocked) {
      liked.push_back(&preset);
    }
  }
  if (liked.empty()) {
    result.failure = ExportFailure::NothingLiked;
    result.error = "No liked visuals to export";
    return result;
  }

  struct ZipWriterGuard {
    mz_zip_archive zip{};
    bool active = false;
    ~ZipWriterGuard() {
      if (active) {
        mz_zip_writer_end(&zip);
      }
    }
  } guard;

  if (!mz_zip_writer_init_heap(&guard.zip, 0, 65536)) {
    result.error = "failed to initialize ZIP writer";
    return result;
  }
  guard.active = true;

  struct ManifestEntry {
    std::string id;
    std::string name;
    std::string author;
    std::string path;
  };
  std::vector<ManifestEntry> manifest_entries;
  std::set<std::string> used_preset_paths;
  std::set<std::string> referenced_textures;
  std::size_t entries_added = 0;
  std::size_t total_uncompressed = 0;
  // Reserve 1 entry for manifest.json so total ZIP entries never exceed limits.max_entries.
  const std::size_t max_content_entries = limits.max_entries > 1U ? limits.max_entries - 1U : 0U;

  for (const core::PresetMetadata* preset : liked) {
    if (entries_added >= max_content_entries) {
      ++result.presets_skipped;
      continue;
    }
    std::string read_err;
    const auto bytes = read_file_bounded(fs::path(preset->path), limits.max_file_bytes, read_err);
    if (!bytes) {
      ++result.presets_skipped;
      continue;
    }
    if (bytes->size() > limits.max_total_bytes - total_uncompressed) {
      ++result.presets_skipped;
      continue;
    }

    const std::string base_stem = sanitize_ascii_stem(
        preset->name.empty() ? fs::path(preset->path).stem().string() : preset->name, 60U);
    std::string zip_rel = "presets/" + base_stem + ".milk";
    for (int n = 2; used_preset_paths.contains(zip_rel); ++n) {
      zip_rel = "presets/" + base_stem + "_" + std::to_string(n) + ".milk";
    }
    if (zip_rel.size() > limits.max_filename_len) {
      ++result.presets_skipped;
      continue;
    }
    used_preset_paths.insert(zip_rel);

    if (!mz_zip_writer_add_mem(&guard.zip, zip_rel.c_str(), bytes->data(), bytes->size(),
                               MZ_DEFAULT_LEVEL)) {
      result.error = "failed to write preset to ZIP";
      return result;
    }
    ++entries_added;
    total_uncompressed += bytes->size();

    const std::string_view milk_text(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    for (const std::string& ref : extract_texture_references(milk_text)) {
      referenced_textures.insert(ref);
    }

    manifest_entries.push_back(ManifestEntry{
        .id = preset->id,
        .name = preset->name,
        .author = preset->author,
        .path = zip_rel,
    });
    ++result.presets_exported;
  }

  if (manifest_entries.empty()) {
    result.failure = ExportFailure::Unreadable;
    result.error = "could not read liked preset files";
    return result;
  }

  // Build manifest.json first so its uncompressed size is accounted for against limits.
  std::string manifest = "{\n";
  manifest += "  \"version\": 1,\n";
  manifest += "  \"generated_by\": \"spectrae_export\",\n";
  manifest += "  \"presets\": [\n";
  for (std::size_t i = 0; i < manifest_entries.size(); ++i) {
    const ManifestEntry& e = manifest_entries[i];
    manifest += "    {\n";
    manifest += std::format("      \"id\": \"{}\",\n", json_escape(e.id));
    manifest += std::format("      \"name\": \"{}\",\n", json_escape(e.name));
    manifest += std::format("      \"author\": \"{}\",\n", json_escape(e.author));
    manifest += std::format("      \"path\": \"{}\",\n", json_escape(e.path));
    manifest += "      \"tier\": \"tv-safe\",\n";
    manifest += "      \"favorite\": true\n";
    manifest += (i + 1U < manifest_entries.size()) ? "    },\n" : "    }\n";
  }
  manifest += "  ]\n}\n";

  if (manifest.size() > limits.max_file_bytes ||
      manifest.size() > limits.max_total_bytes - total_uncompressed) {
    result.failure = ExportFailure::TooLarge;
    result.error = "export exceeds archive size limit";
    return result;
  }
  total_uncompressed += manifest.size();

  // Locate and bundle referenced textures from the search directories within ImportLimits.
  if (!referenced_textures.empty() && entries_added < max_content_entries) {
    std::map<std::string, fs::path, std::less<>> available_textures;
    for (const fs::path& dir : texture_search_dirs) {
      std::error_code ec;
      if (dir.empty() || !fs::is_directory(dir, ec)) {
        continue;
      }
      for (const fs::directory_entry& entry : fs::directory_iterator(dir, ec)) {
        if (ec) {
          break;
        }
        if (!entry.is_regular_file(ec)) {
          continue;
        }
        const fs::path p = entry.path();
        if (!is_projectm_texture_extension(p.extension().string())) {
          continue;
        }
        const std::string stem_lower = to_lower_ascii(p.stem().string());
        available_textures.try_emplace(stem_lower, p);
      }
    }

    std::set<std::string> added_tex_paths;
    for (const std::string& ref : referenced_textures) {
      if (entries_added >= max_content_entries) {
        break;
      }
      const auto it = available_textures.find(ref);
      if (it == available_textures.end()) {
        continue;
      }
      std::string read_err;
      const auto tex_bytes = read_file_bounded(it->second, limits.max_file_bytes, read_err);
      if (!tex_bytes || tex_bytes->size() > limits.max_total_bytes - total_uncompressed) {
        continue;
      }
      const std::string ext = to_lower_ascii(it->second.extension().string());
      const std::string tex_name = sanitize_ascii_stem(it->second.stem().string(), 64U) + ext;
      const std::string zip_rel = "textures/" + tex_name;
      if (zip_rel.size() > limits.max_filename_len || !added_tex_paths.insert(zip_rel).second) {
        continue;
      }
      if (!mz_zip_writer_add_mem(&guard.zip, zip_rel.c_str(), tex_bytes->data(), tex_bytes->size(),
                                 MZ_DEFAULT_LEVEL)) {
        result.error = "failed to write texture to ZIP";
        return result;
      }
      ++entries_added;
      total_uncompressed += tex_bytes->size();
      ++result.textures_exported;
    }
  }

  if (!mz_zip_writer_add_mem(&guard.zip, "manifest.json", manifest.data(), manifest.size(),
                             MZ_DEFAULT_LEVEL)) {
    result.error = "failed to write manifest to ZIP";
    return result;
  }

  void* heap_buf = nullptr;
  std::size_t heap_size = 0;
  if (!mz_zip_writer_finalize_heap_archive(&guard.zip, &heap_buf, &heap_size)) {
    result.error = "failed to finalize ZIP archive";
    return result;
  }
  if (heap_size > limits.max_zip_bytes) {
    mz_free(heap_buf);
    result.failure = ExportFailure::TooLarge;
    result.error = "export exceeds archive size limit";
    return result;
  }
  out_zip.assign(static_cast<const std::uint8_t*>(heap_buf),
                 static_cast<const std::uint8_t*>(heap_buf) + heap_size);
  mz_free(heap_buf);
  result.ok = true;
  return result;
}

ExportResult export_liked_to_file(std::span<const core::PresetMetadata> presets,
                                  std::span<const fs::path> texture_search_dirs,
                                  const fs::path& output_zip_path, const ImportLimits& limits) {
  std::vector<std::uint8_t> zip_bytes;
  ExportResult result = export_liked_to_bytes(presets, texture_search_dirs, zip_bytes, limits);
  if (!result.ok) {
    return result;
  }
  if (!write_file_atomic(output_zip_path, zip_bytes)) {
    result.ok = false;
    result.error = "failed to write export ZIP file";
  }
  return result;
}

#if !defined(_WIN32)
ExportResult export_liked_to_fd(std::span<const core::PresetMetadata> presets,
                                std::span<const fs::path> texture_search_dirs, OwnedFd fd,
                                const ImportLimits& limits, const std::atomic<bool>* closing) {
  ExportResult result;
  if (fd.get() < 0) {
    result.error = "invalid file descriptor";
    return result;
  }
  std::vector<std::uint8_t> zip_bytes;
  result = export_liked_to_bytes(presets, texture_search_dirs, zip_bytes, limits);
  if (!result.ok) {
    return result;
  }
  const auto error = write_fd_apart(std::move(fd), std::move(zip_bytes), closing);
  result.error = error.value_or("the file is still being written");
  result.ok = result.error.empty();
  return result;
}
#endif

} // namespace spectrae::adapters::preset_manifest
