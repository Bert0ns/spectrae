#include "ui/language.hpp"

namespace spectrae::ui {

Language language_for(std::string_view tag) noexcept {
  const bool italian = tag.size() >= 2U && (tag[0] == 'i' || tag[0] == 'I') &&
                       (tag[1] == 't' || tag[1] == 'T') &&
                       (tag.size() == 2U || tag[2] == '-' || tag[2] == '_');
  return italian ? Language::Italian : Language::English;
}

std::string fill(std::string_view pattern, std::initializer_list<std::string_view> args) {
  std::string text;
  for (std::size_t i = 0; i < pattern.size(); ++i) {
    if (pattern[i] == '{' && i + 2U < pattern.size() && pattern[i + 2U] == '}') {
      const auto index = static_cast<std::size_t>(pattern[i + 1U] - '0');
      if (index < args.size()) {
        text += args.begin()[index];
      }
      i += 2U;
    } else {
      text += pattern[i];
    }
  }
  return text;
}

} // namespace spectrae::ui
