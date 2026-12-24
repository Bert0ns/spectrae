#pragma once

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <string_view>

namespace spectrae::ui {

// The languages of the UI. Hosts read the system's and hand it to the controller.
enum class Language : std::uint8_t {
  English,
  Italian,
};

// The UI language for the system's preferred one, a tag such as "it", "it-CH", or "it_IT": Italian
// for any kind of Italian, else English.
[[nodiscard]] Language language_for(std::string_view tag) noexcept;

// `pattern` with {0} to {9} replaced by `args`. Braces in `args` stay as they are.
[[nodiscard]] std::string fill(std::string_view pattern,
                               std::initializer_list<std::string_view> args);

// One text of the UI in every language. An empty translation, placeholders that differ, or a
// character outside Latin-1, which the fonts may lack, do not compile.
class Phrase {
public:
  consteval Phrase(const char* english, const char* italian)
      : english_(english), italian_(italian) {
    if (english_.empty() || italian_.empty()) {
      throw std::logic_error("a translation is missing");
    }
    if (placeholders(english_) != placeholders(italian_)) {
      throw std::logic_error("the placeholders differ");
    }
  }

  // A literal, so it ends in a zero.
  [[nodiscard]] constexpr std::string_view in(Language language) const noexcept {
    return language == Language::Italian ? italian_ : english_;
  }
  [[nodiscard]] std::string in(Language language,
                               std::initializer_list<std::string_view> args) const {
    return fill(in(language), args);
  }

private:
  // A bit for each placeholder in `text`.
  static consteval unsigned placeholders(std::string_view text) {
    unsigned found = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
      if (static_cast<unsigned char>(text[i]) > 0xC3U) {
        throw std::logic_error("a character outside Latin-1");
      }
      if (text[i] == '{') {
        if (i + 2U >= text.size() || text[i + 1U] < '0' || text[i + 1U] > '9' ||
            text[i + 2U] != '}') {
          throw std::logic_error("a placeholder is not {0} to {9}");
        }
        found |= 1U << static_cast<unsigned>(text[i + 1U] - '0');
      }
    }
    return found;
  }

  std::string_view english_;
  std::string_view italian_;
};

// A text about a number, {0}. {1} is free for a name. Both languages use the singular for 1 only.
struct CountedPhrase {
  Phrase one;
  Phrase other;

  [[nodiscard]] std::string in(Language language, std::size_t count,
                               std::string_view name = {}) const {
    return (count == 1U ? one : other).in(language, {std::to_string(count), name});
  }
};

} // namespace spectrae::ui
