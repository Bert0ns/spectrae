#include "adapters/preset_manifest/combined_preset_repository.hpp"

#include "adapters/preset_manifest/preset_import_export.hpp"
#include "adapters/preset_manifest/preset_manifest_repository.hpp"
#include "core/json.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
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

CombinedPresetRepository::PrefMap
CombinedPresetRepository::load_prefs_map(const std::filesystem::path& path) {
  PrefMap prefs;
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

CombinedPresetRepository::CombinedPresetRepository(
    std::unique_ptr<ports::IPresetRepository> bundled, std::filesystem::path imported_dir,
    std::filesystem::path preferences_path, std::vector<core::PresetMetadata> built_in,
    WithoutPreferencesFile no_file)
    : bundled_(std::move(bundled)), imported_dir_(std::move(imported_dir)),
      preferences_path_(std::move(preferences_path)), built_in_(std::move(built_in)) {
  if (preferences_path_.empty() && no_file == WithoutPreferencesFile::KeepInMemory) {
    memory_prefs_.emplace();
  }
}

std::vector<core::PresetMetadata> CombinedPresetRepository::list_presets() {
  std::vector<core::PresetMetadata> presets;
  if (bundled_) {
    presets = bundled_->list_presets();
  }
  std::vector<core::PresetMetadata> added = built_in_;
  std::vector<core::PresetMetadata> imported = load_imported_presets(imported_dir_);
  added.insert(added.end(), std::make_move_iterator(imported.begin()),
               std::make_move_iterator(imported.end()));
  const auto bundled_count = presets.size();
  presets.insert(presets.end(), std::make_move_iterator(added.begin()),
                 std::make_move_iterator(added.end()));
  if (!memory_prefs_ && (preferences_path_.empty() || added.empty())) {
    return presets;
  }
  const PrefMap stored_prefs = memory_prefs_ ? PrefMap{} : load_prefs_map(preferences_path_);
  const PrefMap& prefs = memory_prefs_ ? *memory_prefs_ : stored_prefs;
  // The bundled repository applies file preferences before returning its presets.
  for (std::size_t i = memory_prefs_ ? 0 : bundled_count; i < presets.size(); ++i) {
    auto& preset = presets[i];
    if (const auto it = prefs.find(preset.id); it != prefs.end()) {
      preset.favorite = it->second.favorite;
      preset.banned = it->second.banned;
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
  core::PresetMetadata preset;
  preset.id = id;
  preset.favorite = favorite;
  preset.banned = banned;
  return save_preferences({&preset, 1});
}

bool CombinedPresetRepository::save_preferences(std::span<const core::PresetMetadata> presets) {
  if (!preferences_path_.empty()) {
    PresetManifestRepository writer({}, preferences_path_);
    return writer.save_preferences(presets);
  }
  if (!memory_prefs_) {
    return bundled_ ? bundled_->save_preferences(presets) : false;
  }
  if (std::ranges::any_of(presets, [](const auto& preset) { return preset.id.empty(); })) {
    return false;
  }
  for (const auto& preset : presets) {
    memory_prefs_->insert_or_assign(preset.id, PrefFlags{preset.favorite, preset.banned});
  }
  return true;
}

bool CombinedPresetRepository::save_thumbnail(std::string_view id, std::string_view thumbnail) {
  if (imported_dir_.empty()) {
    return false;
  }
  return save_imported_thumbnail(imported_dir_, id, thumbnail);
}

} // namespace spectrae::adapters::preset_manifest
