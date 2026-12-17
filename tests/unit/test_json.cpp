#include "core/json.hpp"

#include <catch2/catch_test_macros.hpp>

#include <limits>
#include <optional>
#include <string>
#include <variant>

namespace spectrae::core {
namespace {

TEST_CASE("JSON survives a parse, write, parse round trip", "[core][json]") {
  const std::string text = R"({"s": "a\"\\\n\u0001\u00e9", "n": [0, -1.5, 0.1, 1e300, 2147483648],
                              "deep": {"t": true, "f": false, "z": null}, "o": {}, "a": []})";
  const std::optional<JsonValue> first = parse_json(text);
  REQUIRE(first.has_value());
  const std::string written = write_json(*first);
  const std::optional<JsonValue> second = parse_json(written);
  REQUIRE(second.has_value());
  CHECK(write_json(*second) == written);

  const auto& root = std::get<JsonObject>(second->data);
  CHECK(std::get<std::string>(find_field(root, "s")->data) == "a\"\\\n\x01\xC3\xA9");
  const auto& numbers = std::get<JsonArray>(find_field(root, "n")->data);
  REQUIRE(numbers.size() == 5U);
  CHECK(std::get<double>(numbers[2].data) == 0.1);
  CHECK(std::get<double>(numbers[3].data) == 1e300);
  CHECK(find_field(root, "missing") == nullptr);
}

TEST_CASE("JSON is written indented, with whole numbers kept whole", "[core][json]") {
  const JsonValue value{JsonObject{{"version", JsonValue{1.0}},
                                   {"list", JsonValue{JsonArray{JsonValue{true}}}},
                                   {"empty", JsonValue{JsonObject{}}},
                                   {"bad", JsonValue{std::numeric_limits<double>::infinity()}}}};
  CHECK(write_json(value) == "{\n  \"version\": 1,\n  \"list\": [\n    true\n  ],\n"
                             "  \"empty\": {},\n  \"bad\": null\n}\n");
}

TEST_CASE("JSON parsing rejects malformed text", "[core][json]") {
  for (const char* text : {"", "{", "{} x", "[1,]", "{\"a\" 1}", "01", "1e999", "\"\\ud800\"",
                           "nul", "\"tab\tinside\""}) {
    CAPTURE(text);
    CHECK_FALSE(parse_json(text).has_value());
  }
  CHECK(parse_json(std::string(60, '[') + std::string(60, ']')).has_value());
  CHECK_FALSE(parse_json(std::string(70, '[') + std::string(70, ']')).has_value());
  CHECK(parse_json("\xEF\xBB\xBF 1 ").has_value());
}

} // namespace
} // namespace spectrae::core
