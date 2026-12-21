#include "adapters/preset_manifest/combined_preset_repository.hpp"

#include "adapters/preset_manifest/preset_import_export.hpp"
#include "adapters/preset_manifest/preset_manifest_repository.hpp"
#include "core/json.hpp"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

namespace spectrae::adapters::preset_manifest {
namespace {

using core::find_field;
using core::JsonObject;
using core::JsonValue;
using core::parse_json;
using core::strip_utf8_bom;

struct PrefFlags {
  bool favorite = false;
  bool banned = false;
};

using PrefMap = std::map<std::string, PrefFlags, std::less<>>;

PrefMap load_prefs_map(const std::filesystem::path& path) {
  PrefMap prefs;
  if (path.empty()) {
    return prefs;
  }
  std::error_code ec;
  if (!std::filesystem::is_regular_file(path, ec) || ec) {
    return prefs;
  }
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    return prefs;
  }
  const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
  if (strip_utf8_bom(text).find_first_not_of(" \t\r\n") == std::string_view::npos) {
    return prefs;
  }
  const auto root = parse_json(text);
  if (!root || !root->is_object()) {
    return prefs;
  }
  const JsonValue* prefs_val = find_field(std::get<JsonObject>(root->data), "preferences");
  if (prefs_val == nullptr || !prefs_val->is_object()) {
    return prefs;
  }
  for (const auto& [id, val] : std::get<JsonObject>(prefs_val->data)) {
    if (id.empty() || !val.is_object()) {
      continue;
    }
    const auto& entry = std::get<JsonObject>(val.data);
    PrefFlags flags;
    if (const JsonValue* fav = find_field(entry, "favorite"); fav != nullptr && fav->is_bool()) {
      flags.favorite = std::get<bool>(fav->data);
    }
    if (const JsonValue* ban = find_field(entry, "banned"); ban != nullptr && ban->is_bool()) {
      flags.banned = std::get<bool>(ban->data);
    }
    prefs[id] = flags;
  }
  return prefs;
}

std::optional<std::string> read_text_file(const std::filesystem::path& path) {
  std::error_code ec;
  if (path.empty() || !std::filesystem::is_regular_file(path, ec) || ec) {
    return std::nullopt;
  }
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    return std::nullopt;
  }
  return std::string{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

} // namespace

CombinedPresetRepository::CombinedPresetRepository(
    std::unique_ptr<ports::IPresetRepository> bundled, std::filesystem::path imported_dir,
    std::filesystem::path preferences_path, std::vector<core::PresetMetadata> built_in)
    : bundled_(std::move(bundled)), imported_dir_(std::move(imported_dir)),
      preferences_path_(std::move(preferences_path)), built_in_(std::move(built_in)) {}

std::vector<core::PresetMetadata> CombinedPresetRepository::list_presets() {
  std::vector<core::PresetMetadata> presets;
  if (bundled_) {
    presets = bundled_->list_presets();
  }
  std::vector<core::PresetMetadata> added = built_in_;
  std::vector<core::PresetMetadata> imported = load_imported_presets(imported_dir_);
  added.insert(added.end(), std::make_move_iterator(imported.begin()),
               std::make_move_iterator(imported.end()));
  if (!added.empty()) {
    const PrefMap prefs = load_prefs_map(preferences_path_);
    for (core::PresetMetadata& item : added) {
      if (const auto it = prefs.find(item.id); it != prefs.end()) {
        item.favorite = it->second.favorite;
        item.banned = it->second.banned;
      }
      presets.push_back(std::move(item));
    }
  }
  return presets;
}

std::optional<std::string> CombinedPresetRepository::read_preset_text(std::string_view id) {
  if (id.empty()) {
    return std::nullopt;
  }
  for (const core::PresetMetadata& item : load_imported_presets(imported_dir_)) {
    if (item.id == id) {
      return read_text_file(std::filesystem::path(item.path));
    }
  }
  return bundled_ ? bundled_->read_preset_text(id) : std::nullopt;
}

bool CombinedPresetRepository::save_preference(std::string_view id, bool favorite, bool banned) {
  if (id.empty()) {
    return false;
  }
  if (!preferences_path_.empty()) {
    // Reuse PresetManifestRepository's atomic preferences writer so bundled and imported presets
    // share one preferences.json file regardless of whether a bundled manifest exists.
    PresetManifestRepository writer({}, preferences_path_);
    return writer.save_preference(id, favorite, banned);
  }
  return bundled_ ? bundled_->save_preference(id, favorite, banned) : false;
}

bool CombinedPresetRepository::save_thumbnail(std::string_view id, std::string_view thumbnail) {
  if (imported_dir_.empty()) {
    return false;
  }
  return save_imported_thumbnail(imported_dir_, id, thumbnail);
}

} // namespace spectrae::adapters::preset_manifest
