#include "hosts/android/accessibility.hpp"
#include "shell/app_info.hpp"
#include "shell/build_version.hpp"
#include "shell/controller.hpp"
#include "ui/layout.hpp"
#include "ui/layout_lint.hpp"
#include "ui/long_text.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstddef>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

using namespace spectrae;
using shell::Controller;
using shell::HostRequest;
using shell::Key;
using ui::LongText;
using ui::TextStyle;
using ui::UiAction;
using ui::UiScreen;

namespace {

std::optional<std::string> shipped_license(std::string_view name) {
  std::ifstream file(std::string(SPECTRAE_LICENSE_DIR) + "/" + std::string(name), std::ios::binary);
  if (!file) {
    return std::nullopt;
  }
  return std::string(std::istreambuf_iterator<char>(file), {});
}

const ui::WidgetBox* find(const ui::LayoutResult& layout, std::string_view id) {
  const auto found = std::find_if(layout.widgets.begin(), layout.widgets.end(),
                                  [id](const ui::WidgetBox& w) { return w.id == id; });
  return found == layout.widgets.end() ? nullptr : &*found;
}

std::size_t license_lines(const ui::LayoutResult& layout) {
  return static_cast<std::size_t>(
      std::count_if(layout.widgets.begin(), layout.widgets.end(),
                    [](const ui::WidgetBox& w) { return w.id.starts_with("license_line_"); }));
}

struct About {
  Controller controller;

  explicit About(const ui::Viewport& viewport = ui::mobile_viewport()) {
    controller.set_viewport(viewport);
    controller.set_input_mode(ui::default_input_mode(viewport));
    controller.set_app_info(shell::load_app_info(shipped_license));
    controller.dispatch(UiAction::OpenScreen, {.screen = UiScreen::Settings});
    controller.press_widget("settings_about");
    REQUIRE(controller.state().screen == UiScreen::About);
  }
};

} // namespace

TEST_CASE("a long text joins the lines its file breaks, and nothing else", "[ui][text]") {
  const LongText text("Library 1 (MIT)\r\n"
                      "---------------\r\n"
                      "\r\n"
                      "Copyright 2005 Somebody, Inc.\r\n"
                      "All rights reserved.\r\n"
                      "\r\n\r\n"
                      "  Permission is hereby granted, free of charge, to any person obtaining\r\n"
                      "a copy of this software and associated documentation files, to deal in\r\n"
                      "it:\r\n"
                      "  * the first item, which is long enough to fill the line completely up\r\n"
                      "    to its end\r\n"
                      "  * the second item\r\n");
  CHECK(text.paragraphs() ==
        std::vector<std::string>{
            "Library 1 (MIT)", "---------------", "", "Copyright 2005 Somebody, Inc.",
            "All rights reserved.", "",
            "Permission is hereby granted, free of charge, to any person obtaining a copy of this "
            "software and associated documentation files, to deal in it:",
            "* the first item, which is long enough to fill the line completely up to its end",
            "* the second item"});
  CHECK(LongText("").paragraphs().empty());
  CHECK(LongText("\n\n").wrap(TextStyle::Secondary, 100.0F, 1.0F).empty());
}

TEST_CASE("a long text wraps every word into the width and keeps the result", "[ui][text]") {
  for (const std::string_view name : {"AGPL-3.0.txt", "LGPL-2.1.txt", "NOTICE.txt"}) {
    INFO(name);
    const std::optional<std::string> file = shipped_license(name);
    REQUIRE(file);
    const LongText text(*file);
    for (const float width : {90.0F, 292.0F, 700.0F}) {
      const std::vector<LongText::Line>& lines = text.wrap(TextStyle::Secondary, width, 1.0F);
      bool fits = true;
      std::vector<std::string> joined(text.paragraphs().size());
      for (const LongText::Line& line : lines) {
        fits = fits && ui::measure_text(TextStyle::Secondary, line.text, 1.0F) <= width;
        joined[line.paragraph] += line.text;
      }
      CHECK(fits);
      bool whole = true;
      for (std::size_t p = 0; p < joined.size(); ++p) {
        std::string expected = text.paragraphs()[p];
        const bool rule = expected.find_first_not_of("-=*") == std::string::npos;
        std::erase(expected, ' ');
        std::erase(joined[p], ' ');
        whole = whole && (rule || joined[p] == expected); // A rule is cut to one line.
      }
      CHECK(whole);

      const auto* const data = lines.data();
      CHECK(text.wrap(TextStyle::Secondary, width, 1.0F).data() == data);
      for (const std::size_t at : {std::size_t{0}, lines.size() / 2U, lines.size() - 1U}) {
        CHECK(text.line_at(text.place_of(at)) == at);
      }
    }
  }
}

TEST_CASE("the app info names the build and degrades without license files", "[desktop][about]") {
  CHECK_FALSE(shell::build_version().empty());
  const auto found = shell::load_app_info(shipped_license);
  CHECK(found->version == shell::build_version());
  REQUIRE(found->licenses.size() == 3U);
  CHECK(std::all_of(found->licenses.begin(), found->licenses.end(),
                    [](const auto& license) { return license.text != nullptr; }));

  // The desktop archives call the AGPL LICENSE.
  const auto archive = shell::load_app_info([](std::string_view name) {
    return name == "LICENSE" ? std::optional<std::string>("AGPL") : std::nullopt;
  });
  CHECK(archive->licenses[0].text != nullptr);
  CHECK(archive->licenses[1].text == nullptr);

  Controller controller;
  controller.set_app_info(archive);
  controller.dispatch(UiAction::OpenScreen, {.screen = UiScreen::About});
  const ui::LayoutResult layout = controller.layout();
  CHECK(find(layout, "about_license_0") != nullptr);
  CHECK(find(layout, "about_license_1") == nullptr); // The row says why it has no button.
  CHECK(find(layout, "about_license_1_subtitle") != nullptr);
  controller.dispatch(UiAction::OpenScreen, {.screen = UiScreen::License, .license = 1});
  CHECK(controller.state().screen == UiScreen::About);
  controller.dispatch(UiAction::OpenScreen, {.screen = UiScreen::License, .license = 9});
  CHECK(controller.state().screen == UiScreen::About);
}

TEST_CASE("Back leads from a license to About, Settings, and the controls", "[desktop][about]") {
  About about(ui::landscape_phone_viewport());
  Controller& controller = about.controller;
  controller.scroll_settings(100000.0F);
  const float offset = controller.state().about_scroll_offset;
  REQUIRE(offset > 0.0F);
  controller.press_widget("about_license_2");
  REQUIRE(controller.state().screen == UiScreen::License);
  CHECK(controller.layout().settings_scroll.title == "Notices");
  CHECK(controller.scroll_settings(500.0F));
  controller.handle_key(Key::Escape);
  CHECK(controller.state().screen == UiScreen::About);
  CHECK(controller.state().about_scroll_offset == offset);
  controller.handle_key(Key::Escape);
  CHECK(controller.state().screen == UiScreen::Settings);
  controller.handle_key(Key::Escape);
  CHECK(controller.state().screen == UiScreen::Controls);

  controller.dispatch(UiAction::OpenScreen, {.screen = UiScreen::License});
  CHECK(controller.state().screen == UiScreen::Controls); // Only About opens one.
}

TEST_CASE("Source code asks the host for the browser and shows the address", "[desktop][about]") {
  for (const ui::Viewport& viewport : ui::default_viewports()) {
    INFO("viewport=" << viewport.name);
    About about(viewport);
    CHECK(about.controller.press_widget("about_source") == HostRequest::OpenSourceCode);
    CHECK(about.controller.state().screen == UiScreen::About);
    about.controller.show_status_message(ui::words::kNoBrowser);
    const ui::LayoutResult layout = about.controller.layout();
    CHECK(find(layout, "message") != nullptr);
    CHECK(ui::lint_layout(layout).passed());
    // On a TV without a browser the address is all there is, so it is never cut.
    CHECK(find(layout, "about_source_subtitle")->label == "github.com/Bert0ns/spectrae");
  }
}

TEST_CASE("Privacy policy asks the host for the browser and shows the address",
          "[desktop][about]") {
  for (const ui::Viewport& viewport : ui::default_viewports()) {
    INFO("viewport=" << viewport.name);
    About about(viewport);
    CHECK(about.controller.press_widget("about_privacy") == HostRequest::OpenPrivacyPolicy);
    CHECK(about.controller.state().screen == UiScreen::About);
    about.controller.handle_key(Key::Down); // Scrolls the row into view where it is below the fold.
    const ui::LayoutResult layout = about.controller.layout();
    CHECK(ui::lint_layout(layout).passed());
    // The address a store listing names, whole, for a device without a browser.
    CHECK(find(layout, "about_privacy_subtitle")->label == "bert0ns.github.io/spectrae/privacy/");
  }
}

TEST_CASE("a remote reaches all of About and scrolls a license", "[desktop][about]") {
  About about(ui::tv_viewport());
  Controller& controller = about.controller;
  CHECK(controller.layout().focused_id == "about_source");
  controller.handle_key(Key::Down);
  CHECK(controller.layout().focused_id == "about_privacy");
  controller.handle_key(Key::Down);
  controller.handle_key(Key::Down);
  controller.handle_key(Key::Down);
  CHECK(controller.layout().focused_id == "about_license_2");
  controller.handle_key(Key::Enter);
  REQUIRE(controller.state().screen == UiScreen::License);

  int presses = 0;
  while (controller.state().license_scroll_offset <
             controller.layout().settings_scroll.max_scroll &&
         presses < 1000) {
    const ui::SettingsScrollInfo before = controller.layout().settings_scroll;
    controller.handle_key(Key::Down);
    ++presses;
    REQUIRE(controller.state().license_scroll_offset > before.scroll_offset);
    REQUIRE(controller.state().license_scroll_offset <=
            before.scroll_offset + before.content_rect.h); // No line is skipped.
  }
  CHECK(presses > 10);
  CHECK(controller.layout().focused_id == "close");
  controller.handle_key(Key::Up);
  CHECK(controller.state().license_scroll_offset < controller.layout().settings_scroll.max_scroll);
  controller.handle_key(Key::Enter); // Close.
  CHECK(controller.state().screen == UiScreen::About);
  CHECK(controller.layout().focused_id == "about_license_2");

  for (int i = 0; i < 5; ++i) {
    controller.handle_key(Key::Up);
  }
  CHECK(controller.layout().focused_id == "close");
  CHECK(controller.state().about_scroll_offset == 0.0F); // The version is back in view.
}

TEST_CASE("a license lays out only the lines in view and stays at the same words",
          "[desktop][about]") {
  About about;
  Controller& controller = about.controller;
  controller.press_widget("about_license_0");
  REQUIRE(controller.state().screen == UiScreen::License);
  const LongText& text = *controller.state().app_info->licenses[0].text;
  for (const float delta : {0.0F, 12345.0F, 1000000.0F}) {
    controller.scroll_settings(delta);
    const ui::LayoutResult layout = controller.layout();
    CHECK(ui::lint_layout(layout).passed());
    const ui::SettingsScrollInfo& scroll = layout.settings_scroll;
    CHECK(license_lines(layout) > 5U);
    CHECK(static_cast<float>(license_lines(layout)) <=
          scroll.content_rect.h / scroll.line_height + 2.0F);
  }

  controller.scroll_settings(-0.5F * controller.layout().settings_scroll.max_scroll);
  const auto top = [&] {
    const ui::SettingsScrollInfo scroll = controller.layout().settings_scroll;
    return text.place_of(
        static_cast<std::size_t>(scroll.scroll_offset / scroll.line_height + 0.1F));
  };
  const LongText::Place before = top();
  REQUIRE(before.paragraph > 0U);
  controller.set_viewport(ui::landscape_phone_viewport());
  const LongText::Place after = top();
  CHECK(after.paragraph == before.paragraph);
  CHECK(after.offset <= before.offset);
}

TEST_CASE("a scrolled license keeps its words at the top through every new width",
          "[desktop][about]") {
  About about;
  Controller& controller = about.controller;
  controller.press_widget("about_license_0");
  const LongText& text = *controller.state().app_info->licenses[0].text;
  const auto top_line = [&] {
    const ui::SettingsScrollInfo scroll = controller.layout().settings_scroll;
    return static_cast<std::size_t>(scroll.scroll_offset / scroll.line_height + 0.1F);
  };
  ui::Viewport viewport = controller.viewport();
  viewport.width = 1200;
  controller.set_viewport(viewport);
  controller.scroll_settings(0.5F * controller.layout().settings_scroll.max_scroll);

  std::size_t lines = text.lines().size();
  for (const int width : {360, 1200, 420}) {
    CAPTURE(width);
    const LongText::Place before = text.place_of(top_line());
    viewport.width = width;
    controller.set_viewport(viewport);
    REQUIRE(controller.layout().settings_scroll.max_scroll > 0.0F);
    REQUIRE(text.lines().size() != lines); // The text wraps elsewhere.
    lines = text.lines().size();
    CHECK(top_line() == text.line_at(before));
  }
}

TEST_CASE("TalkBack reads About by paragraph and scrolls the licenses", "[android][about]") {
  using hosts::android::accessibility_nodes;
  using hosts::android::AccessibilityAction;
  using hosts::android::AccessibilityNode;
  using hosts::android::AccessibilityRole;
  About about;
  Controller& controller = about.controller;
  const auto labels = [&](AccessibilityRole role) {
    std::vector<std::string> found;
    for (const AccessibilityNode& node : accessibility_nodes(controller.layout())) {
      if (node.role == role) {
        found.push_back(node.label);
      }
    }
    return found;
  };
  const std::vector<std::string> texts = labels(AccessibilityRole::Text);
  CHECK(std::count(texts.begin(), texts.end(),
                   ui::words::kFlashingWarning.in(ui::Language::English)) == 1);
  CHECK(std::any_of(texts.begin(), texts.end(), [](const std::string& text) {
    return text.starts_with("Copyright \xC2\xA9 2026 "); // UTF-8 with every compiler.
  }));
  CHECK(std::count(texts.begin(), texts.end(), "Version " + std::string(shell::build_version())) ==
        1);
  const std::vector<std::string> buttons = labels(AccessibilityRole::Button);
  CHECK(std::count(buttons.begin(), buttons.end(),
                   "Source code, github.com/Bert0ns/spectrae, Open") == 1);
  CHECK(std::count(buttons.begin(), buttons.end(),
                   "Privacy policy, bert0ns.github.io/spectrae/privacy/, Open") == 1);

  controller.press_widget("about_license_0");
  const auto& paragraphs = controller.state().app_info->licenses[0].text->paragraphs();
  const std::vector<std::string> read = labels(AccessibilityRole::Text);
  // The title, then whole paragraphs in their order.
  REQUIRE(read.size() > 3U);
  CHECK(read[0] == "GNU AGPL 3.0");
  auto from = paragraphs.begin();
  for (std::size_t i = 1; i < read.size(); ++i) {
    from = std::find(from, paragraphs.end(), read[i]);
    REQUIRE(from != paragraphs.end());
    ++from;
  }
  const std::vector<AccessibilityNode> nodes = accessibility_nodes(controller.layout());
  const auto list = std::find_if(nodes.begin(), nodes.end(), [](const AccessibilityNode& n) {
    return n.role == AccessibilityRole::List;
  });
  REQUIRE(list != nodes.end());
  CHECK(list->label == "GNU AGPL 3.0");
  hosts::android::perform_accessibility_action(controller, list->widget_id,
                                               AccessibilityAction::ScrollForward);
  CHECK(controller.state().license_scroll_offset > 0.0F);
}
