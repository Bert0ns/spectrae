#include "imported_manifest.hpp"

#include "adapters/preset_manifest/preset_import_export.hpp"
#include "core/json.hpp"
#include "file_io.hpp"
#include "import_validation.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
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
using core::json_escape;
using core::JsonArray;
using core::JsonObject;
using core::JsonValue;
using core::parse_json;

} // namespace

std::vector<ImportedRecord> read_imported_manifest(const fs::path& imported_dir) {
  const fs::path manifest_path = imported_dir / "manifest.json";
  std::string err;
  const auto bytes = read_file_bounded(manifest_path, std::size_t{8} * 1024U * 1024U, err);
  if (!bytes) {
    return {};
  }
  const std::string_view text(reinterpret_cast<const char*>(bytes->data()), bytes->size());
  const auto root = parse_json(text);
  if (!root || !root->is_object()) {
    return {};
  }
  const auto& root_obj = std::get<JsonObject>(root->data);
  if (const JsonValue* ver = find_field(root_obj, "version")) {
    if (!ver->is_number() || std::get<double>(ver->data) != 1.0) {
      return {};
    }
  }
  const JsonValue* presets_val = find_field(root_obj, "presets");
  if (presets_val == nullptr || !presets_val->is_array()) {
    return {};
  }

  std::vector<ImportedRecord> records;
  for (const JsonValue& item : std::get<JsonArray>(presets_val->data)) {
    if (!item.is_object()) {
      continue;
    }
    const auto& obj = std::get<JsonObject>(item.data);
    const JsonValue* id_val = find_field(obj, "id");
    const JsonValue* path_val = find_field(obj, "path");
    if (id_val == nullptr || !id_val->is_string() || path_val == nullptr ||
        !path_val->is_string()) {
      continue;
    }
    ImportedRecord rec;
    rec.id = std::get<std::string>(id_val->data);
    rec.path = std::get<std::string>(path_val->data);
    if (rec.id.empty() || rec.path.empty() || !is_safe_relative_manifest_path(fs::path(rec.path))) {
      continue;
    }
    if (const JsonValue* name_val = find_field(obj, "name");
        name_val != nullptr && name_val->is_string()) {
      rec.name = std::get<std::string>(name_val->data);
    }
    if (const JsonValue* author_val = find_field(obj, "author");
        author_val != nullptr && author_val->is_string()) {
      rec.author = std::get<std::string>(author_val->data);
    }
    if (const JsonValue* sha_val = find_field(obj, "sha256");
        sha_val != nullptr && sha_val->is_string()) {
      rec.sha256 = std::get<std::string>(sha_val->data);
    }
    if (const JsonValue* thumb_val = find_field(obj, "thumbnail");
        thumb_val != nullptr && thumb_val->is_string()) {
      const std::string& candidate = std::get<std::string>(thumb_val->data);
      if (!candidate.empty() && is_safe_relative_manifest_path(fs::path(candidate))) {
        rec.thumbnail = candidate;
      }
    }
    if (const JsonValue* fav_val = find_field(obj, "favorite");
        fav_val != nullptr && fav_val->is_bool()) {
      rec.favorite = std::get<bool>(fav_val->data);
    }
    if (rec.sha256.empty()) {
      std::string read_err;
      if (const auto file_bytes =
              read_file_bounded(imported_dir / fs::path(rec.path), 4U * 1024U * 1024U, read_err)) {
        rec.sha256 = sha256_hex(*file_bytes);
      }
    }
    records.push_back(std::move(rec));
  }
  return records;
}

bool write_imported_manifest(const fs::path& imported_dir,
                             const std::vector<ImportedRecord>& records) {
  std::string out = "{\n";
  out += "  \"version\": 1,\n";
  out += "  \"generated_by\": \"spectrae_import\",\n";
  out += "  \"presets\": [";
  if (!records.empty()) {
    out.push_back('\n');
    for (std::size_t i = 0; i < records.size(); ++i) {
      const ImportedRecord& r = records[i];
      out += "    {\n";
      out += std::format("      \"id\": \"{}\",\n", json_escape(r.id));
      out += std::format("      \"name\": \"{}\",\n", json_escape(r.name));
      out += std::format("      \"author\": \"{}\",\n", json_escape(r.author));
      out += std::format("      \"path\": \"{}\",\n", json_escape(r.path));
      out += "      \"tier\": \"tv-safe\",\n";
      out += std::format("      \"sha256\": \"{}\",\n", json_escape(r.sha256));
      out += std::format("      \"thumbnail\": \"{}\",\n", json_escape(r.thumbnail));
      out += std::format("      \"favorite\": {}\n", r.favorite ? "true" : "false");
      out += (i + 1U < records.size()) ? "    },\n" : "    }\n";
    }
    out += "  ";
  }
  out += "]\n}\n";
  const auto span =
      std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(out.data()), out.size());
  return write_file_atomic(imported_dir / "manifest.json", span);
}

bool save_imported_thumbnail(const fs::path& imported_dir, std::string_view preset_id,
                             std::string_view thumbnail_rel_path) {
  if (preset_id.empty() || thumbnail_rel_path.empty() ||
      !is_safe_relative_manifest_path(fs::path(thumbnail_rel_path))) {
    return false;
  }
  std::vector<ImportedRecord> records = read_imported_manifest(imported_dir);
  bool found = false;
  for (ImportedRecord& rec : records) {
    if (rec.id == preset_id) {
      rec.thumbnail = std::string(thumbnail_rel_path);
      found = true;
      break;
    }
  }
  return found && write_imported_manifest(imported_dir, records);
}

std::vector<core::PresetMetadata> load_imported_presets(const fs::path& imported_dir) {
  if (imported_dir.empty()) {
    return {}; // Not the manifest of the working directory.
  }
  const std::vector<ImportedRecord> records = read_imported_manifest(imported_dir);
  std::vector<core::PresetMetadata> out;
  out.reserve(records.size());
  for (const ImportedRecord& rec : records) {
    core::PresetMetadata meta;
    meta.id = rec.id;
    meta.name = rec.name.empty() ? rec.id : rec.name;
    meta.author = rec.author;
    meta.path = (imported_dir / fs::path(rec.path)).string();
    meta.tier = core::PresetTier::TvSafe;
    // Imports have no avg_motion (so mood_of() returns Flow) and no flashes_per_second.
    meta.favorite = rec.favorite;
    meta.thumbnail = rec.thumbnail;
    meta.imported = true;
    out.push_back(std::move(meta));
  }
  return out;
}

} // namespace spectrae::adapters::preset_manifest
