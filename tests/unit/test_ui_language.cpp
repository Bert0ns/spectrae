#include "hosts/desktop/desktop_controller.hpp"
#include "hosts/desktop/transfer_message.hpp"
#include "ui/language.hpp"
#include "ui/layout.hpp"
#include "ui/scene_registry.hpp"
#include "ui/words.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

using namespace spectrae;
using ui::Language;
namespace words = ui::words;

namespace {

constexpr std::string_view kEllipsis = "\xE2\x80\xA6";

std::vector<std::string> cut_texts(const ui::LayoutResult& layout) {
  std::vector<std::string> ids;
  for (const ui::WidgetBox& w : layout.widgets) {
    if (w.visible && w.label.ends_with(kEllipsis)) {
      ids.push_back(w.id);
    }
  }
  return ids;
}

ui::Rect intersection(const ui::Rect& a, const ui::Rect& b) {
  const float x = std::max(a.x, b.x);
  const float y = std::max(a.y, b.y);
  return {x, y, std::max(0.0F, std::min(a.x + a.w, b.x + b.w) - x),
          std::max(0.0F, std::min(a.y + a.h, b.y + b.h) - y)};
}

// Where the glyphs of a line are.
ui::Rect ink(const ui::WidgetBox& w) {
  const float spare = std::max(0.0F, w.rect.w - w.text_width_px);
  const ui::Rect drawn{w.rect.x + (w.center_text ? spare * 0.5F : 0.0F), w.rect.y,
                       std::min(w.rect.w, w.text_width_px), w.rect.h};
  return w.clip_rect ? intersection(drawn, *w.clip_rect) : drawn;
}

// Pairs of texts of one surface that cover each other.
std::vector<std::string> overlaps(const ui::LayoutResult& layout) {
  std::vector<const ui::WidgetBox*> texts;
  for (const ui::WidgetBox& w : layout.widgets) {
    if (w.visible && !w.label.empty()) {
      texts.push_back(&w);
    }
  }
  std::vector<std::string> found;
  for (std::size_t i = 0; i < texts.size(); ++i) {
    for (std::size_t j = i + 1U; j < texts.size(); ++j) {
      const ui::Rect both = intersection(ink(*texts[i]), ink(*texts[j]));
      if (texts[i]->surface == texts[j]->surface && both.w > 1.0F && both.h > 1.0F) {
        found.push_back(texts[i]->id + " over " + texts[j]->id);
      }
    }
  }
  return found;
}

} // namespace

TEST_CASE("the UI is Italian for any kind of Italian, else English", "[ui][language]") {
  for (const char* tag : {"it", "IT", "it-IT", "it_CH", "it-Latn-IT"}) {
    INFO(tag);
    CHECK(ui::language_for(tag) == Language::Italian);
  }
  for (const char* tag : {"", "i", "en", "en-IT", "ita", "fr", "C"}) {
    INFO(tag);
    CHECK(ui::language_for(tag) == Language::English);
  }
}

TEST_CASE("placeholders are filled by number and leave braces in names alone", "[ui][language]") {
  CHECK(ui::fill("{1} and {0}", {"a", "b"}) == "b and a");
  CHECK(words::kHiddenMessage.in(Language::Italian, {"a {0} b"}) == "Nascosto: a {0} b");
}

TEST_CASE("counts use the singular for one only", "[ui][language]") {
  CHECK(words::kRestoredCount.in(Language::English, 1) == "Restored 1 visual");
  CHECK(words::kRestoredCount.in(Language::English, 0) == "Restored 0 visuals");
  CHECK(words::kRestoredCount.in(Language::Italian, 1) == "Ripristinato 1 visual");
  CHECK(words::kRestoredCount.in(Language::Italian, 12) == "Ripristinati 12 visual");
  CHECK(words::kChipCount.in(Language::Italian, 2, "Calmi") == "Calmi, 2 visual");
}

TEST_CASE("import and export results are sentences in both languages", "[ui][language][import]") {
  using adapters::preset_manifest::ExportFailure;
  using hosts::desktop::export_message;
  using hosts::desktop::import_message;
  constexpr Language kEn = Language::English;
  constexpr Language kIt = Language::Italian;

  CHECK(import_message({.added = 2, .duplicates = 1, .failed = 1}, kEn) ==
        "Added 2 visuals. 1 already in library. 1 could not be read");
  CHECK(import_message({.added = 2, .duplicates = 1, .failed = 1}, kIt) ==
        "Aggiunti 2 visual. 1 era già in libreria. 1 non si può leggere");
  CHECK(import_message({.added = 1, .duplicates = 3, .failed = 2}, kIt) ==
        "Aggiunto 1 visual. 3 erano già in libreria. 2 non si possono leggere");
  CHECK(import_message({}, kIt) == "Nessun visual trovato");
  CHECK(import_message({.duplicates = 4}, kIt) == "Già in libreria");
  CHECK(import_message({.failed = 1}, kEn) == "Could not read 1 file");
  CHECK(import_message({.failed = 3}, kIt) == "Impossibile leggere 3 file");

  CHECK(export_message({.ok = true, .presets_exported = 3, .presets_skipped = 1}, kIt) ==
        "Esportati 3 visual. 1 saltato");
  CHECK(export_message({.failure = ExportFailure::NothingLiked, .error = "log"}, kEn) ==
        "No liked visuals to export");
  CHECK(export_message({.failure = ExportFailure::TooLarge, .error = "log"}, kIt) ==
        "Troppi visual con Mi piace per un solo .zip");
  CHECK(export_message({.error = "log"}, kIt) == "Impossibile esportare i visual");
}

TEST_CASE("a new system language relabels the open screen", "[ui][language][controller]") {
  hosts::desktop::DesktopController controller;
  controller.set_viewport(ui::mobile_viewport());
  controller.dispatch(ui::UiAction::ShowOverlay);
  const auto labels = [&controller](std::string_view id) {
    for (const ui::WidgetBox& w : controller.layout().widgets) {
      if (w.id == id) {
        return w.accessible_label;
      }
    }
    return std::string("no widget");
  };
  CHECK(labels("next") == "Next visual");

  const std::uint64_t revision = controller.revision();
  controller.set_language(Language::Italian);
  CHECK(controller.revision() != revision); // The hosts draw and tell TalkBack again.
  CHECK(controller.state().screen == ui::UiScreen::Controls);
  CHECK(labels("next") == "Visual successivo");
  CHECK(labels("play_pause_lock") == "Resta su questo visual");

  controller.set_language(Language::English);
  CHECK(labels("next") == "Next visual");
}

TEST_CASE("every scene fits in Italian in every viewport", "[ui][language][lint]") {
  for (const ui::SceneSpec& english : ui::default_scenes()) {
    if (english.state.language != Language::English) {
      continue;
    }
    ui::SceneSpec italian = english;
    italian.state.language = Language::Italian;
    std::vector<ui::Viewport> viewports = ui::default_viewports();
    ui::Viewport large = ui::narrow_phone_viewport(); // The tightest: 320 dp at the largest text.
    large.name = "phone_narrow_large_text";
    large.text_scale = 1.3F;
    viewports.push_back(large);
    ui::Viewport large_landscape = ui::landscape_phone_viewport();
    large_landscape.name = "phone_landscape_large_text";
    large_landscape.text_scale = 1.3F;
    viewports.push_back(large_landscape);
    for (const ui::Viewport& viewport : viewports) {
      INFO(english.id << " on " << viewport.name);
      const ui::SceneEvaluation before = ui::evaluate_scene(english, viewport);
      const ui::SceneEvaluation after = ui::evaluate_scene(italian, viewport);
      if (viewport.name.ends_with("large_text") && viewport.name != "phone_large_text") {
        CHECK(after.lint.text_overflow_ok);
      } else {
        CHECK(after.lint.passed());
      }

      // Only what is cut in English may be: names, never the words of the app.
      const std::vector<std::string> cut_before = cut_texts(before.layout);
      for (const std::string& id : cut_texts(after.layout)) {
        const bool name = id == "preset_title" || id == "preset_author" || id == "message_text";
        INFO(id);
        CHECK((name || std::find(cut_before.begin(), cut_before.end(), id) != cut_before.end()));
      }
      const std::vector<std::string> over_before = overlaps(before.layout);
      for (const std::string& pair : overlaps(after.layout)) {
        INFO(pair);
        CHECK(std::find(over_before.begin(), over_before.end(), pair) != over_before.end());
      }
      // The focus moves over the same widgets.
      CHECK(after.focus_chain == before.focus_chain);
    }
  }
}
