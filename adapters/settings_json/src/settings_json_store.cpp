#include "adapters/settings_json/settings_json_store.hpp"

#include "core/json.hpp"

#include <array>
#include <cmath>
#include <cstddef>
#include <fstream>
#include <ios>
#include <iterator>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>

namespace spectrae::adapters::settings_json {
namespace {

using core::JsonObject;
using core::JsonValue;

constexpr double kVersion = 1.0;

// Stored names, in enum order.
constexpr std::array<std::string_view, 5> kPoolNames{"everything", "liked", "calm", "flow", "wild"};
// Older versions stored a style, "milkdrop" or "spectrum". See UserSettings::open_on_spectrum_bars.
constexpr std::string_view kOldStyleKey = "style";
constexpr std::string_view kOldSpectrumStyle = "spectrum";
// Older versions stored "device" or "microphone" here and never applied it (#181).
constexpr std::string_view kOldAudioKey = "audio_source";

// Each read leaves `out` alone when the field is missing or has the wrong type.
void read(const JsonObject& root, std::string_view key, bool& out) {
  if (const JsonValue* value = core::find_field(root, key); value != nullptr && value->is_bool()) {
    out = std::get<bool>(value->data);
  }
}

void read(const JsonObject& root, std::string_view key, std::string& out) {
  if (const JsonValue* value = core::find_field(root, key);
      value != nullptr && value->is_string()) {
    out = std::get<std::string>(value->data);
  }
}

void read(const JsonObject& root, std::string_view key, int& out) {
  const JsonValue* value = core::find_field(root, key);
  if (value == nullptr || !value->is_number()) {
    return;
  }
  const double number = std::get<double>(value->data);
  if (number == std::trunc(number) && number >= double{std::numeric_limits<int>::min()} &&
      number <= double{std::numeric_limits<int>::max()}) {
    out = static_cast<int>(number);
  }
}

template <typename Enum, std::size_t N>
void read(const JsonObject& root, std::string_view key, Enum& out,
          const std::array<std::string_view, N>& names) {
  std::string name;
  read(root, key, name);
  for (std::size_t i = 0; i < N; ++i) {
    if (names[i] == name) {
      out = static_cast<Enum>(i);
    }
  }
}

template <typename Enum, std::size_t N>
JsonValue name_of(Enum value, const std::array<std::string_view, N>& names) {
  return JsonValue{std::string(names.at(static_cast<std::size_t>(value)))};
}

// Replaces the field, or appends it.
void write(JsonObject& root, std::string_view key, JsonValue value) {
  bool written = false;
  std::erase_if(root, [&](auto& member) {
    if (member.first != key) {
      return false;
    }
    if (written) {
      return true; // A repeated key.
    }
    member.second = value;
    written = true;
    return false;
  });
  if (!written) {
    root.emplace_back(std::string(key), std::move(value));
  }
}

std::filesystem::path with_suffix(std::filesystem::path path, std::string_view suffix) {
  path += suffix;
  return path;
}

// The stored object, empty if there is none yet. Returns nullopt when the file must stay as it is.
std::optional<JsonObject> read_root(const std::filesystem::path& path) {
  std::error_code ec;
  if (!std::filesystem::exists(path, ec)) {
    return ec ? std::nullopt : std::optional<JsonObject>{JsonObject{}};
  }
  if (!std::filesystem::is_regular_file(path, ec)) {
    return std::nullopt;
  }
  std::string text;
  {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
      return std::nullopt;
    }
    text.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    if (file.bad()) {
      return std::nullopt;
    }
  }

  std::optional<JsonValue> json = core::parse_json(text);
  if (!json || !json->is_object()) {
    std::filesystem::rename(path, with_suffix(path, ".bad"), ec);
    return ec ? std::nullopt : std::optional<JsonObject>{JsonObject{}};
  }
  JsonObject root = std::get<JsonObject>(std::move(json->data));
  if (const JsonValue* version = core::find_field(root, "version");
      version != nullptr && version->is_number() && std::get<double>(version->data) > kVersion) {
    return std::nullopt;
  }
  return root;
}

bool write_atomically(const std::filesystem::path& path, const std::string& body) {
  std::error_code ec;
  if (path.has_parent_path()) {
    std::filesystem::create_directories(path.parent_path(), ec);
    if (ec) {
      return false;
    }
  }
  const std::filesystem::path tmp_path = with_suffix(path, ".tmp");
  std::ofstream out(tmp_path, std::ios::binary | std::ios::trunc);
  if (!out) {
    return false;
  }
  out.write(body.data(), static_cast<std::streamsize>(body.size()));
  out.close();
  if (out) {
    std::filesystem::rename(tmp_path, path, ec);
    if (!ec) {
      return true;
    }
  }
  std::filesystem::remove(tmp_path, ec);
  return false;
}

} // namespace

SettingsJsonStore::SettingsJsonStore(std::filesystem::path path) : path_(std::move(path)) {}

core::UserSettings SettingsJsonStore::load() {
  core::UserSettings settings;
  const std::optional<JsonObject> root = read_root(path_);
  if (!root) {
    return settings;
  }
  read(*root, "pool", settings.pool, kPoolNames);
  read(*root, "auto_advance_seconds", settings.auto_advance_seconds);
  read(*root, "bass_reaction_percent", settings.bass_reaction_percent);
  read(*root, "skip_flashing", settings.skip_flashing);
  read(*root, "keep_screen_clean", settings.keep_screen_clean);
  std::string old_style;
  read(*root, kOldStyleKey, old_style);
  settings.open_on_spectrum_bars = old_style == kOldSpectrumStyle;
  read(*root, "output_device", settings.output_device);
  read(*root, "show_performance", settings.show_performance);
  read(*root, "vsync", settings.vsync);
  read(*root, "frame_limit_fps", settings.frame_limit_fps);
  read(*root, "photosensitivity_accepted", settings.photosensitivity_accepted);
  read(*root, "first_run_done", settings.first_run_done);
  return core::validated(std::move(settings));
}

bool SettingsJsonStore::save(const core::UserSettings& settings) {
  std::optional<JsonObject> root = read_root(path_);
  if (!root) {
    return false;
  }
  const core::UserSettings valid = core::validated(settings);
  write(*root, "version", JsonValue{kVersion});
  write(*root, "pool", name_of(valid.pool, kPoolNames));
  write(*root, "auto_advance_seconds", JsonValue{static_cast<double>(valid.auto_advance_seconds)});
  write(*root, "bass_reaction_percent",
        JsonValue{static_cast<double>(valid.bass_reaction_percent)});
  write(*root, "skip_flashing", JsonValue{valid.skip_flashing});
  write(*root, "keep_screen_clean", JsonValue{valid.keep_screen_clean});
  if (valid.open_on_spectrum_bars) { // Not done yet, so the next start still has to know.
    write(*root, kOldStyleKey, JsonValue{std::string(kOldSpectrumStyle)});
  } else {
    std::erase_if(*root, [](const auto& member) { return member.first == kOldStyleKey; });
  }
  std::erase_if(*root, [](const auto& member) { return member.first == kOldAudioKey; });
  write(*root, "output_device", JsonValue{valid.output_device});
  write(*root, "show_performance", JsonValue{valid.show_performance});
  write(*root, "vsync", JsonValue{valid.vsync});
  write(*root, "frame_limit_fps", JsonValue{static_cast<double>(valid.frame_limit_fps)});
  write(*root, "photosensitivity_accepted", JsonValue{valid.photosensitivity_accepted});
  write(*root, "first_run_done", JsonValue{valid.first_run_done});
  return write_atomically(path_, core::write_json(JsonValue{*std::move(root)}));
}

} // namespace spectrae::adapters::settings_json
