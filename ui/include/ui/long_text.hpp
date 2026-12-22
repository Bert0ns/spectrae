#pragma once

#include "ui/text.hpp"

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace spectrae::ui {

// A plain text file too long to lay out whole, such as a license. Lines the file breaks to fit its
// own column are joined again, so the text fills any width. Not thread-safe: wrap() keeps its last
// result.
class LongText {
public:
  struct Line {
    std::string_view text; // Empty between paragraphs. Points into paragraphs().
    std::size_t paragraph = 0;
  };

  explicit LongText(std::string_view file);
  LongText(const LongText&) = delete;
  LongText& operator=(const LongText&) = delete;

  // One entry per paragraph, heading, or list item; empty for a blank line.
  [[nodiscard]] const std::vector<std::string>& paragraphs() const {
    return paragraphs_;
  }

  // The lines that fit in `width` pixels. Only a new style, width, or density wraps again.
  const std::vector<Line>& wrap(TextStyle style, float width, float density) const;
  // The last result of wrap().
  [[nodiscard]] const std::vector<Line>& lines() const {
    return lines_;
  }

  // Where a line of lines() starts, whatever the width was, and the line that shows that place now.
  struct Place {
    std::size_t paragraph = 0;
    std::size_t offset = 0;
  };
  [[nodiscard]] Place place_of(std::size_t line) const;
  [[nodiscard]] std::size_t line_at(Place place) const;

private:
  std::vector<std::string> paragraphs_;
  mutable std::vector<Line> lines_;
  mutable TextStyle style_ = TextStyle::Secondary;
  mutable float width_ = -1.0F;
  mutable float density_ = 0.0F;
};

} // namespace spectrae::ui
