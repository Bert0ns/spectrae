#include "adapters/preset_manifest/preset_manifest_repository.hpp"

#include <cctype>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <locale>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

namespace spectrae::adapters::preset_manifest {
namespace {

constexpr int kMaxJsonDepth = 64;

struct JsonValue;
using JsonArray = std::vector<JsonValue>;
using JsonObject = std::vector<std::pair<std::string, JsonValue>>;

struct JsonValue {
  using Storage = std::variant<std::nullptr_t, bool, double, std::string, JsonArray, JsonObject>;
  Storage data = nullptr;

  [[nodiscard]] bool is_bool() const {
    return std::holds_alternative<bool>(data);
  }
  [[nodiscard]] bool is_number() const {
    return std::holds_alternative<double>(data);
  }
  [[nodiscard]] bool is_string() const {
    return std::holds_alternative<std::string>(data);
  }
  [[nodiscard]] bool is_array() const {
    return std::holds_alternative<JsonArray>(data);
  }
  [[nodiscard]] bool is_object() const {
    return std::holds_alternative<JsonObject>(data);
  }
};

const JsonValue* find_field(const JsonObject& obj, std::string_view key) {
  const JsonValue* match = nullptr;
  for (const auto& [k, v] : obj) {
    if (k == key) {
      match = &v;
    }
  }
  return match;
}

class JsonParser {
public:
  explicit JsonParser(std::string_view src) : src_(src) {}

  std::optional<JsonValue> parse() {
    skip_ws();
    auto val = parse_value(0);
    if (!val) {
      return std::nullopt;
    }
    skip_ws();
    if (pos_ != src_.size()) {
      return std::nullopt;
    }
    return val;
  }

private:
  std::string_view src_;
  std::size_t pos_ = 0;

  void skip_ws() {
    while (pos_ < src_.size()) {
      const char ch = src_[pos_];
      if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') {
        ++pos_;
      } else {
        break;
      }
    }
  }

  bool consume(char expected) {
    if (pos_ < src_.size() && src_[pos_] == expected) {
      ++pos_;
      return true;
    }
    return false;
  }

  bool consume_literal(std::string_view lit) {
    if (src_.substr(pos_, lit.size()) == lit) {
      pos_ += lit.size();
      return true;
    }
    return false;
  }

  static std::optional<std::uint32_t> parse_hex4(std::string_view hex) {
    if (hex.size() != 4) {
      return std::nullopt;
    }
    std::uint32_t value = 0;
    for (const char ch : hex) {
      value <<= 4U;
      if (ch >= '0' && ch <= '9') {
        value |= static_cast<std::uint32_t>(ch - '0');
      } else if (ch >= 'a' && ch <= 'f') {
        value |= static_cast<std::uint32_t>(ch - 'a' + 10);
      } else if (ch >= 'A' && ch <= 'F') {
        value |= static_cast<std::uint32_t>(ch - 'A' + 10);
      } else {
        return std::nullopt;
      }
    }
    return value;
  }

  static void append_utf8(std::string& out, std::uint32_t cp) {
    if (cp <= 0x7FU) {
      out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFU) {
      out.push_back(static_cast<char>(0xC0U | (cp >> 6U)));
      out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    } else if (cp <= 0xFFFFU) {
      out.push_back(static_cast<char>(0xE0U | (cp >> 12U)));
      out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
      out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    } else {
      out.push_back(static_cast<char>(0xF0U | (cp >> 18U)));
      out.push_back(static_cast<char>(0x80U | ((cp >> 12U) & 0x3FU)));
      out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
      out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    }
  }

  std::optional<std::string> parse_string() {
    if (!consume('"')) {
      return std::nullopt;
    }
    std::string out;
    while (pos_ < src_.size()) {
      const unsigned char ch = static_cast<unsigned char>(src_[pos_++]);
      if (ch == '"') {
        return out;
      }
      if (ch < 0x20U) {
        return std::nullopt;
      }
      if (ch != '\\') {
        out.push_back(static_cast<char>(ch));
        continue;
      }
      if (pos_ >= src_.size()) {
        return std::nullopt;
      }
      const char esc = src_[pos_++];
      switch (esc) {
      case '"':
      case '\\':
      case '/':
        out.push_back(esc);
        break;
      case 'b':
        out.push_back('\b');
        break;
      case 'f':
        out.push_back('\f');
        break;
      case 'n':
        out.push_back('\n');
        break;
      case 'r':
        out.push_back('\r');
        break;
      case 't':
        out.push_back('\t');
        break;
      case 'u': {
        if (pos_ + 4 > src_.size()) {
          return std::nullopt;
        }
        const auto cp = parse_hex4(src_.substr(pos_, 4));
        if (!cp) {
          return std::nullopt;
        }
        pos_ += 4;
        std::uint32_t codepoint = *cp;
        if (codepoint >= 0xDC00U && codepoint <= 0xDFFFU) {
          return std::nullopt;
        }
        if (codepoint >= 0xD800U && codepoint <= 0xDBFFU) {
          if (pos_ + 6 > src_.size() || src_[pos_] != '\\' || src_[pos_ + 1] != 'u') {
            return std::nullopt;
          }
          const auto low = parse_hex4(src_.substr(pos_ + 2, 4));
          if (!low || *low < 0xDC00U || *low > 0xDFFFU) {
            return std::nullopt;
          }
          pos_ += 6;
          codepoint = 0x10000U + ((codepoint - 0xD800U) << 10U) + (*low - 0xDC00U);
        }
        append_utf8(out, codepoint);
        break;
      }
      default:
        return std::nullopt;
      }
    }
    return std::nullopt;
  }

  std::optional<double> parse_number() {
    const std::size_t start = pos_;
    if (pos_ < src_.size() && src_[pos_] == '-') {
      ++pos_;
    }
    if (pos_ >= src_.size()) {
      return std::nullopt;
    }
    if (src_[pos_] == '0') {
      ++pos_;
    } else if (src_[pos_] >= '1' && src_[pos_] <= '9') {
      while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_])) != 0) {
        ++pos_;
      }
    } else {
      return std::nullopt;
    }

    if (pos_ < src_.size() && src_[pos_] == '.') {
      ++pos_;
      if (pos_ >= src_.size() || std::isdigit(static_cast<unsigned char>(src_[pos_])) == 0) {
        return std::nullopt;
      }
      while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_])) != 0) {
        ++pos_;
      }
    }

    if (pos_ < src_.size() && (src_[pos_] == 'e' || src_[pos_] == 'E')) {
      ++pos_;
      if (pos_ < src_.size() && (src_[pos_] == '+' || src_[pos_] == '-')) {
        ++pos_;
      }
      if (pos_ >= src_.size() || std::isdigit(static_cast<unsigned char>(src_[pos_])) == 0) {
        return std::nullopt;
      }
      while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_])) != 0) {
        ++pos_;
      }
    }

    // Android NDK libc++ does not yet implement floating-point std::from_chars, so parse the
    // already-validated JSON number with the classic C locale.
    std::istringstream stream(std::string(src_.substr(start, pos_ - start)));
    stream.imbue(std::locale::classic());
    double value = 0.0;
    stream >> value;
    if (!stream || stream.peek() != std::char_traits<char>::eof() || !std::isfinite(value)) {
      return std::nullopt;
    }
    return value;
  }

  std::optional<JsonValue> parse_array(int depth) {
    if (!consume('[')) {
      return std::nullopt;
    }
    JsonArray items;
    skip_ws();
    if (consume(']')) {
      return JsonValue{std::move(items)};
    }
    for (;;) {
      skip_ws();
      auto elem = parse_value(depth + 1);
      if (!elem) {
        return std::nullopt;
      }
      items.push_back(std::move(*elem));
      skip_ws();
      if (consume(']')) {
        return JsonValue{std::move(items)};
      }
      if (!consume(',')) {
        return std::nullopt;
      }
    }
  }

  std::optional<JsonValue> parse_object(int depth) {
    if (!consume('{')) {
      return std::nullopt;
    }
    JsonObject members;
    skip_ws();
    if (consume('}')) {
      return JsonValue{std::move(members)};
    }
    for (;;) {
      skip_ws();
      auto key = parse_string();
      if (!key) {
        return std::nullopt;
      }
      skip_ws();
      if (!consume(':')) {
        return std::nullopt;
      }
      skip_ws();
      auto val = parse_value(depth + 1);
      if (!val) {
        return std::nullopt;
      }
      members.emplace_back(std::move(*key), std::move(*val));
      skip_ws();
      if (consume('}')) {
        return JsonValue{std::move(members)};
      }
      if (!consume(',')) {
        return std::nullopt;
      }
    }
  }

  std::optional<JsonValue> parse_value(int depth) {
    if (depth > kMaxJsonDepth || pos_ >= src_.size()) {
      return std::nullopt;
    }
    const char ch = src_[pos_];
    if (ch == '{') {
      return parse_object(depth);
    }
    if (ch == '[') {
      return parse_array(depth);
    }
    if (ch == '"') {
      auto str = parse_string();
      if (!str) {
        return std::nullopt;
      }
      return JsonValue{std::move(*str)};
    }
    if (ch == 't') {
      return consume_literal("true") ? std::optional<JsonValue>{JsonValue{true}} : std::nullopt;
    }
    if (ch == 'f') {
      return consume_literal("false") ? std::optional<JsonValue>{JsonValue{false}} : std::nullopt;
    }
    if (ch == 'n') {
      return consume_literal("null") ? std::optional<JsonValue>{JsonValue{nullptr}} : std::nullopt;
    }
    if (ch == '-' || (ch >= '0' && ch <= '9')) {
      auto num = parse_number();
      if (!num) {
        return std::nullopt;
      }
      return JsonValue{*num};
    }
    return std::nullopt;
  }
};

std::string_view strip_utf8_bom(std::string_view text) {
  constexpr std::string_view kUtf8Bom = "\xEF\xBB\xBF";
  if (text.starts_with(kUtf8Bom)) {
    text.remove_prefix(kUtf8Bom.size());
  }
  return text;
}

std::optional<JsonValue> parse_json(std::string_view text) {
  return JsonParser(strip_utf8_bom(text)).parse();
}

std::string json_escape(std::string_view text) {
  std::string out;
  out.reserve(text.size() + 4);
  for (const unsigned char ch : text) {
    switch (ch) {
    case '"':
      out += "\\\"";
      break;
    case '\\':
      out += "\\\\";
      break;
    case '\b':
      out += "\\b";
      break;
    case '\f':
      out += "\\f";
      break;
    case '\n':
      out += "\\n";
      break;
    case '\r':
      out += "\\r";
      break;
    case '\t':
      out += "\\t";
      break;
    default:
      if (ch < 0x20U) {
        out += std::format("\\u{:04x}", static_cast<unsigned>(ch));
      } else {
        out.push_back(static_cast<char>(ch));
      }
      break;
    }
  }
  return out;
}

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
  return std::string{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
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
  const std::string_view content = strip_utf8_bom(*text);
  const auto has_non_ws = content.find_first_not_of(" \t\r\n") != std::string_view::npos;
  if (!has_non_ws) {
    return PreferenceMap{};
  }

  const auto root = parse_json(*text);
  if (!root || !root->is_object()) {
    return std::nullopt;
  }
  PreferenceMap prefs;
  const JsonValue* prefs_val = find_field(std::get<JsonObject>(root->data), "preferences");
  if (prefs_val == nullptr) {
    return prefs;
  }
  if (!prefs_val->is_object()) {
    return std::nullopt;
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
  if (id.empty() || preferences_path_.empty()) {
    return false;
  }
  std::optional<PreferenceMap> prefs = load_preferences(preferences_path_);
  if (!prefs) {
    return false;
  }
  (*prefs)[std::string(id)] = PreferenceFlags{favorite, banned};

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
