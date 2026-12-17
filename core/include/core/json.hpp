#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace spectrae::core {

struct JsonValue;
using JsonArray = std::vector<JsonValue>;
// Members in file order; a repeated key stays in the list.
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

// The last member with that key, or nullptr.
[[nodiscard]] const JsonValue* find_field(const JsonObject& object, std::string_view key);

[[nodiscard]] std::string_view strip_utf8_bom(std::string_view text);

// Strict JSON with an optional UTF-8 BOM. Returns nullopt on any syntax error, trailing text,
// nesting deeper than 64 levels, or a number that does not fit a double.
[[nodiscard]] std::optional<JsonValue> parse_json(std::string_view text);

// Escapes text for use between double quotes.
[[nodiscard]] std::string json_escape(std::string_view text);

// Indented JSON with a trailing newline. parse_json() reads it back to the same value.
[[nodiscard]] std::string write_json(const JsonValue& value);

} // namespace spectrae::core
