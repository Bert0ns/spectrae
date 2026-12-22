#include "ui/long_text.hpp"

#include <algorithm>
#include <cctype>
#include <utility>

namespace spectrae::ui {
namespace {

// A shorter line ends where its author wanted it to: a heading, or a line of a list.
constexpr std::size_t kMinFullLine = 50;

// The words of `line` with one space between them. wrap() relies on that.
std::string single_spaced(std::string_view line) {
  std::string out;
  for (const char c : line) {
    if (c != ' ' && c != '\t' && c != '\r' && c != '\f') {
      out.push_back(c);
    } else if (!out.empty() && out.back() != ' ') {
      out.push_back(' ');
    }
  }
  if (out.ends_with(' ')) {
    out.pop_back();
  }
  return out;
}

// The underline of a heading.
bool is_rule(std::string_view text) {
  return !text.empty() && (text[0] == '-' || text[0] == '=' || text[0] == '*') &&
         text.find_first_not_of(text[0]) == std::string_view::npos;
}

// "* text", "- text", "a) text", "1. text"
bool starts_item(std::string_view text) {
  if (text.size() < 3U) {
    return false;
  }
  const bool bullet = (text[0] == '*' || text[0] == '-') && text[1] == ' ';
  const bool numbered = std::isalnum(static_cast<unsigned char>(text[0])) != 0 &&
                        (text[1] == ')' || text[1] == '.') && text[2] == ' ';
  return bullet || numbered;
}

std::size_t next_char_end(std::string_view text, std::size_t pos) {
  ++pos;
  while (pos < text.size() && (static_cast<unsigned char>(text[pos]) & 0xC0U) == 0x80U) {
    ++pos;
  }
  return pos;
}

// How many bytes of `text` fit, at least one character.
std::size_t fitting(TextStyle style, std::string_view text, float width, float density) {
  std::size_t end = next_char_end(text, 0);
  while (end < text.size()) {
    const std::size_t next = next_char_end(text, end);
    if (measure_text(style, text.substr(0, next), density) > width) {
      break;
    }
    end = next;
  }
  return end;
}

} // namespace

LongText::LongText(std::string_view file) {
  std::vector<std::string> block; // The lines since the last blank one.
  const auto flush = [&] {
    std::size_t column = 0;
    for (const std::string& line : block) {
      column = std::max(column, line.size());
    }
    for (std::size_t i = 0; i < block.size(); ++i) {
      const std::string_view line = block[i];
      if (i > 0U) {
        // The line before was full if the first word of this one had no room on it.
        const std::string_view before = block[i - 1U];
        const std::size_t word = std::min(line.find(' '), line.size());
        if (before.size() >= kMinFullLine && before.size() + 1U + word > column &&
            !is_rule(before) && !is_rule(line) && !starts_item(line)) {
          paragraphs_.back().append(" ").append(line);
          continue;
        }
      }
      paragraphs_.emplace_back(line);
    }
    block.clear();
  };
  while (!file.empty()) {
    const std::size_t end = std::min(file.find('\n'), file.size());
    std::string line = single_spaced(file.substr(0, end));
    file.remove_prefix(std::min(end + 1U, file.size()));
    if (!line.empty()) {
      block.push_back(std::move(line));
      continue;
    }
    flush();
    if (!paragraphs_.empty() && !paragraphs_.back().empty()) { // One blank line is enough.
      paragraphs_.emplace_back();
    }
  }
  flush();
  if (!paragraphs_.empty() && paragraphs_.back().empty()) {
    paragraphs_.pop_back();
  }
}

const std::vector<LongText::Line>& LongText::wrap(TextStyle style, float width,
                                                  float density) const {
  if (style == style_ && width == width_ && density == density_) {
    return lines_;
  }
  style_ = style;
  width_ = width;
  density_ = density;
  lines_.clear();
  if (width <= 0.0F) {
    return lines_;
  }
  const float space = measure_text(style, " ", density);
  for (std::size_t p = 0; p < paragraphs_.size(); ++p) {
    const std::string_view text = paragraphs_[p];
    if (text.empty() || is_rule(text)) {
      lines_.push_back(
          {text.empty() ? text : text.substr(0, fitting(style, text, width, density)), p});
      continue;
    }
    std::size_t start = 0;
    while (start < text.size()) {
      std::size_t end = start;     // Of the words on the line.
      std::size_t shorter = start; // `end` without the last word.
      float line_w = 0.0F;
      while (end < text.size()) {
        const std::size_t from = end > start ? end + 1U : start;
        const std::size_t to = std::min(text.find(' ', from), text.size());
        const float word_w = measure_text(style, text.substr(from, to - from), density);
        const float with_word = end > start ? line_w + space + word_w : word_w;
        if (with_word > width) {
          break;
        }
        line_w = with_word;
        shorter = end;
        end = to;
      }
      if (end == start) { // A word wider than the line, such as an address.
        const std::size_t word = std::min(text.find(' ', start), text.size()) - start;
        end = start + fitting(style, text.substr(start, word), width, density);
      } else if (shorter > start &&
                 measure_text(style, text.substr(start, end - start), density) > width) {
        end = shorter; // Kerning around the spaces made the sum too small.
      }
      lines_.push_back({text.substr(start, end - start), p});
      start = end < text.size() && text[end] == ' ' ? end + 1U : end;
    }
  }
  return lines_;
}

LongText::Place LongText::place_of(std::size_t line) const {
  if (line >= lines_.size()) {
    return {paragraphs_.size(), 0};
  }
  const Line& at = lines_[line];
  return {at.paragraph, at.text.empty() ? 0U
                                        : static_cast<std::size_t>(
                                              at.text.data() - paragraphs_[at.paragraph].data())};
}

std::size_t LongText::line_at(Place place) const {
  std::size_t found = 0;
  for (std::size_t i = 0; i < lines_.size(); ++i) {
    const Place start = place_of(i);
    if (std::pair(start.paragraph, start.offset) > std::pair(place.paragraph, place.offset)) {
      break;
    }
    found = i;
  }
  return found;
}

} // namespace spectrae::ui
