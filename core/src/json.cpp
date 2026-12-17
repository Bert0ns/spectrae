#include "core/json.hpp"

#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <locale>
#include <sstream>
#include <utility>

namespace spectrae::core {
namespace {

constexpr int kMaxJsonDepth = 64;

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

void append_json(std::string& out, const JsonValue& value, std::size_t depth) {
  const auto new_line = [&out](std::size_t levels) {
    out.push_back('\n');
    out.append(levels * 2U, ' ');
  };
  if (const auto* flag = std::get_if<bool>(&value.data)) {
    out += *flag ? "true" : "false";
  } else if (const auto* number = std::get_if<double>(&value.data)) {
    out += std::isfinite(*number) ? std::format("{}", *number) : "null";
  } else if (const auto* text = std::get_if<std::string>(&value.data)) {
    out += '"' + json_escape(*text) + '"';
  } else if (const auto* items = std::get_if<JsonArray>(&value.data)) {
    out.push_back('[');
    for (std::size_t i = 0; i < items->size(); ++i) {
      out += i > 0U ? "," : "";
      new_line(depth + 1U);
      append_json(out, (*items)[i], depth + 1U);
    }
    if (!items->empty()) {
      new_line(depth);
    }
    out.push_back(']');
  } else if (const auto* members = std::get_if<JsonObject>(&value.data)) {
    out.push_back('{');
    for (std::size_t i = 0; i < members->size(); ++i) {
      out += i > 0U ? "," : "";
      new_line(depth + 1U);
      out += '"' + json_escape((*members)[i].first) + "\": ";
      append_json(out, (*members)[i].second, depth + 1U);
    }
    if (!members->empty()) {
      new_line(depth);
    }
    out.push_back('}');
  } else {
    out += "null";
  }
}

} // namespace

const JsonValue* find_field(const JsonObject& object, std::string_view key) {
  const JsonValue* match = nullptr;
  for (const auto& [name, value] : object) {
    if (name == key) {
      match = &value;
    }
  }
  return match;
}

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

std::string write_json(const JsonValue& value) {
  std::string out;
  append_json(out, value, 0U);
  out.push_back('\n');
  return out;
}

} // namespace spectrae::core
