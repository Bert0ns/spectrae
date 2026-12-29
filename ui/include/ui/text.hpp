#pragma once

#include <string>
#include <string_view>

namespace spectrae::ui {

// The type table in docs/ui/spec.md. Sizes are in dp; `density` (Viewport::density_scale) converts
// them to pixels.
enum class TextStyle {
  Title,      // Library, Settings
  SheetTitle, // What plays next
  Prompt,     // No sound yet
  Section,    // Settings sections
  Name,       // Visual name in the panel
  Body,       // Settings rows
  Paragraph,  // Running text
  Label,      // Buttons, chips
  Secondary,  // Author, second lines
  Caption,    // Author on library cards
  // TV, where nothing uses the smaller styles above.
  TvTitle,    // First run, start hint
  TvName,     // Visual name
  TvAuthor,   // Author, running text
  TvButton,   // Buttons, Settings rows, messages
  TvRowTitle, // Titles of sheets, sections, and library rows
  TvCardName, // Library cards, second lines
};

// Any thread may call the functions below: each thread caches the kerning of the glyph pairs it
// met, in a table of fixed size, so there is nothing to lock or to clear.

// Width in pixels of one line of UTF-8 `text`: advances plus kerning. Invalid bytes and characters
// the font lacks count as the fallback box drawn for them. 0 for a non-positive or non-finite
// density.
[[nodiscard]] float measure_text(TextStyle style, std::string_view text, float density);

// Height in pixels of one line.
[[nodiscard]] float line_height(TextStyle style, float density);

// Distance in pixels from the top of a line to its baseline.
[[nodiscard]] float baseline(TextStyle style, float density);

// `text` when it fits in `max_width` pixels, otherwise its longest prefix of whole characters that
// fits with a trailing ellipsis. Empty when not even the ellipsis fits.
[[nodiscard]] std::string ellipsize(TextStyle style, std::string_view text, float max_width,
                                    float density);

} // namespace spectrae::ui
