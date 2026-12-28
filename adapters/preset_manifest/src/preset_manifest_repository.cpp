#include "adapters/preset_manifest/preset_manifest_repository.hpp"

#include "core/json.hpp"

#include <cstddef>
#include <filesystem>
#include <format>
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
using core::json_escape;
using core::JsonArray;
using core::JsonObject;
using core::JsonValue;
using core::parse_json;
using core::strip_utf8_bom;

bool is_safe_relative_preset_path(const std::filesystem::path& path) {
  if (path.empty() || path.is_absolute() || path.has_root_path()) {
    return false;
  }
  for (const auto& component : path) {
    if (component == "..") {
      return false;
    }
  }
  return true;
}

std::optional<std::string> read_file_text(const std::filesystem::path& path) {
  std::error_code ec;
  if (path.empty() || !std::filesystem::is_regular_file(path, ec) || ec) {
    return std::nullopt;
  }
  std::ifstream file(path, std::ios::binary);
  if (!file) {
    return std::nullopt;
  }
  std::string text;
  char buffer[4096];
  while (file.read(buffer, sizeof(buffer))) {
    text.append(buffer, static_cast<std::size_t>(file.gcount()));
  }
  if (!file.eof() || file.bad()) {
    return std::nullopt;
  }
  text.append(buffer, static_cast<std::size_t>(file.gcount()));
  return text;
}

std::optional<core::PresetTier> parse_tier(std::string_view tier) {
  if (tier == "tv-safe") {
    return core::PresetTier::TvSafe;
  }
  if (tier == "desktop-only") {
    return core::PresetTier::DesktopOnly;
  }
  if (tier == "blocked") {
    return core::PresetTier::Blocked;
  }
  return std::nullopt;
}

std::optional<core::PresetMetadata> parse_preset_entry(const JsonValue& entry) {
  if (!entry.is_object()) {
    return std::nullopt;
  }
  const auto& obj = std::get<JsonObject>(entry.data);
  const JsonValue* id_val = find_field(obj, "id");
  const JsonValue* path_val = find_field(obj, "path");
  const JsonValue* tier_val = find_field(obj, "tier");
  if (id_val == nullptr || !id_val->is_string() || path_val == nullptr || !path_val->is_string() ||
      tier_val == nullptr || !tier_val->is_string()) {
    return std::nullopt;
  }

  const std::string& id = std::get<std::string>(id_val->data);
  const std::string& path = std::get<std::string>(path_val->data);
  const auto tier = parse_tier(std::get<std::string>(tier_val->data));
  if (id.empty() || path.empty() || !tier) {
    return std::nullopt;
  }

  core::PresetName name{.author = "", .title = id};
  if (const JsonValue* name_val = find_field(obj, "name")) {
    if (!name_val->is_string()) {
      return std::nullopt;
    }
    if (!std::get<std::string>(name_val->data).empty()) {
      name = core::split_preset_name(std::get<std::string>(name_val->data));
    }
  }

  core::PresetMetadata meta;
  meta.id = id;
  meta.name = std::move(name.title);
  meta.author = std::move(name.author);
  meta.path = path;
  meta.tier = *tier;

  // Optional fields: a missing or mistyped value is ignored, so older manifests still load.
  if (const JsonValue* author_val = find_field(obj, "author");
      author_val != nullptr && author_val->is_string() &&
      !std::get<std::string>(author_val->data).empty()) {
    meta.author = std::get<std::string>(author_val->data);
  }
  if (const JsonValue* motion_val = find_field(obj, "avg_motion");
      motion_val != nullptr && motion_val->is_number()) {
    meta.avg_motion = static_cast<float>(std::get<double>(motion_val->data));
  }
  if (const JsonValue* flashes_val = find_field(obj, "flashes_per_second");
      flashes_val != nullptr && flashes_val->is_number()) {
    meta.flashes_per_second = static_cast<float>(std::get<double>(flashes_val->data));
  }
  if (const JsonValue* thumbnail_val = find_field(obj, "thumbnail");
      thumbnail_val != nullptr && thumbnail_val->is_string()) {
    meta.thumbnail = std::get<std::string>(thumbnail_val->data);
  }

  if (const JsonValue* fav_val = find_field(obj, "favorite");
      fav_val != nullptr && fav_val->is_bool()) {
    meta.favorite = std::get<bool>(fav_val->data);
  }
  if (const JsonValue* ban_val = find_field(obj, "banned");
      ban_val != nullptr && ban_val->is_bool()) {
    meta.banned = std::get<bool>(ban_val->data);
  }
  return meta;
}

struct PreferenceFlags {
  bool favorite = false;
  bool banned = false;
};

using PreferenceMap = std::map<std::string, PreferenceFlags, std::less<>>;

std::optional<PreferenceMap> set_aside_damaged(const std::filesystem::path& path) {
  auto bad_path = path;
  bad_path += ".bad";
  std::error_code ec;
  std::filesystem::rename(path, bad_path, ec);
  return ec ? std::nullopt : std::optional<PreferenceMap>{PreferenceMap{}};
}

std::optional<PreferenceMap> load_preferences(const std::filesystem::path& path) {
  if (path.empty()) {
    return PreferenceMap{};
  }
  std::error_code ec;
  if (!std::filesystem::exists(path, ec)) {
    return ec ? std::nullopt : std::optional<PreferenceMap>{PreferenceMap{}};
  }
  const auto text = read_file_text(path);
  if (!text) {
    return std::nullopt;
  }
  if (strip_utf8_bom(*text).find_first_not_of(" \t\r\n") == std::string_view::npos) {
    return PreferenceMap{};
  }
  const auto root = parse_json(*text);
  if (!root || !root->is_object()) {
    return set_aside_damaged(path);
  }
  PreferenceMap prefs;
  const JsonValue* prefs_val = find_field(std::get<JsonObject>(root->data), "preferences");
  if (prefs_val == nullptr) {
    return prefs;
  }
  if (!prefs_val->is_object()) {
    return set_aside_damaged(path);
  }
  for (const auto& [id, val] : std::get<JsonObject>(prefs_val->data)) {
    if (id.empty() || !val.is_object()) {
      continue;
    }
    const auto& entry = std::get<JsonObject>(val.data);
    PreferenceFlags flags;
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

std::string serialize_preferences(const PreferenceMap& prefs) {
  std::string out = "{\n  \"preferences\": {";
  if (!prefs.empty()) {
    out.push_back('\n');
    std::size_t idx = 0;
    for (const auto& [id, flags] : prefs) {
      out += std::format("    \"{}\": {{\"favorite\": {}, \"banned\": {}}}", json_escape(id),
                         flags.favorite ? "true" : "false", flags.banned ? "true" : "false");
      if (++idx < prefs.size()) {
        out.push_back(',');
      }
      out.push_back('\n');
    }
    out += "  ";
  }
  out += "}\n}\n";
  return out;
}

std::vector<core::PresetMetadata> load_manifest(const std::filesystem::path& manifest_path) {
  const auto text = read_file_text(manifest_path);
  if (!text) {
    return {};
  }
  const auto root = parse_json(*text);
  if (!root || !root->is_object()) {
    return {};
  }
  const auto& root_obj = std::get<JsonObject>(root->data);
  if (const JsonValue* version = find_field(root_obj, "version")) {
    if (!version->is_number() || std::get<double>(version->data) != 1.0) {
      return {};
    }
  }
  const JsonValue* presets_val = find_field(root_obj, "presets");
  if (presets_val == nullptr || !presets_val->is_array()) {
    return {};
  }

  std::vector<core::PresetMetadata> out;
  for (const JsonValue& item : std::get<JsonArray>(presets_val->data)) {
    if (auto meta = parse_preset_entry(item)) {
      out.push_back(std::move(*meta));
    }
  }
  return out;
}

} // namespace

PresetManifestRepository::PresetManifestRepository(std::filesystem::path manifest_path,
                                                   std::filesystem::path preferences_path)
    : manifest_path_(std::move(manifest_path)), preferences_path_(std::move(preferences_path)) {}

std::vector<core::PresetMetadata> PresetManifestRepository::list_presets() {
  std::vector<core::PresetMetadata> presets = load_manifest(manifest_path_);
  if (presets.empty()) {
    return presets;
  }
  const std::optional<PreferenceMap> prefs = load_preferences(preferences_path_);
  if (!prefs) {
    return presets;
  }
  for (core::PresetMetadata& preset : presets) {
    if (const auto it = prefs->find(preset.id); it != prefs->end()) {
      preset.favorite = it->second.favorite;
      preset.banned = it->second.banned;
    }
  }
  return presets;
}

std::optional<std::string> PresetManifestRepository::read_preset_text(std::string_view id) {
  if (id.empty()) {
    return std::nullopt;
  }
  for (const core::PresetMetadata& preset : load_manifest(manifest_path_)) {
    if (preset.id == id) {
      const std::filesystem::path rel_path(preset.path);
      if (!is_safe_relative_preset_path(rel_path)) {
        return std::nullopt;
      }
      const std::filesystem::path resolved =
          manifest_path_.has_parent_path() ? (manifest_path_.parent_path() / rel_path) : rel_path;
      return read_file_text(resolved);
    }
  }
  return std::nullopt;
}

bool PresetManifestRepository::save_preference(std::string_view id, bool favorite, bool banned) {
  core::PresetMetadata preset;
  preset.id = id;
  preset.favorite = favorite;
  preset.banned = banned;
  return save_preferences({&preset, 1});
}

bool PresetManifestRepository::save_preferences(std::span<const core::PresetMetadata> presets) {
  if (preferences_path_.empty()) {
    return false;
  }
  for (const auto& preset : presets) {
    if (preset.id.empty()) {
      return false;
    }
  }
  if (presets.empty()) {
    return true;
  }
  std::optional<PreferenceMap> prefs = load_preferences(preferences_path_);
  if (!prefs) {
    return false;
  }
  for (const auto& preset : presets) {
    (*prefs)[preset.id] = PreferenceFlags{preset.favorite, preset.banned};
  }

  std::error_code ec;
  if (preferences_path_.has_parent_path()) {
    std::filesystem::create_directories(preferences_path_.parent_path(), ec);
    if (ec) {
      return false;
    }
  }

  auto tmp_path = preferences_path_;
  tmp_path += ".tmp";
  const std::string body = serialize_preferences(*prefs);
  {
    std::ofstream out(tmp_path, std::ios::binary | std::ios::trunc);
    if (!out) {
      return false;
    }
    out.write(body.data(), static_cast<std::streamsize>(body.size()));
    out.flush();
    out.close();
    if (!out) {
      std::filesystem::remove(tmp_path, ec);
      return false;
    }
  }

  std::filesystem::rename(tmp_path, preferences_path_, ec);
  if (ec) {
    std::filesystem::remove(tmp_path, ec);
    return false;
  }
  return true;
}

} // namespace spectrae::adapters::preset_manifest
