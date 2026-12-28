#include "app/session.hpp"
#include "hosts/android/accessibility.hpp"
#include "hosts/desktop/desktop_controller.hpp"
#include "hosts/desktop/host_support.hpp"
#include "ports/i_clock.hpp"
#include "ui/layout.hpp"

#include "contract/null_visualizer_engine.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

using namespace spectrae;
using hosts::android::accessibility_nodes;
using hosts::android::accessibility_virtual_id;
using hosts::android::AccessibilityAction;
using hosts::android::AccessibilityBridge;
using hosts::android::AccessibilityNode;
using hosts::android::AccessibilityRole;
using hosts::android::kAccessibilityClick;
using hosts::android::kAccessibilityFocus;
using hosts::android::kAccessibilityScrollBackward;
using hosts::android::kAccessibilityScrollForward;
using hosts::android::perform_accessibility_action;
using hosts::desktop::DesktopController;

namespace {

std::vector<core::PresetMetadata> test_presets(int count = 3) {
  std::vector<core::PresetMetadata> presets;
  for (int i = 0; i < count; ++i) {
    const std::string id = "p" + std::to_string(i);
    presets.push_back(
        {.id = id, .name = "VISUAL " + id, .path = id, .tier = core::PresetTier::TvSafe});
  }
  return presets;
}

struct Rig {
  ports::FixedClock clock;
  contract::NullVisualizerEngine engine;
  hosts::desktop::BuiltinPresetRepository repository;
  app::Session session{clock, nullptr, &engine, &repository};
  DesktopController controller;

  explicit Rig(int presets = 3) : repository(test_presets(presets)) {
    session.start();
    session.tick({0, 1080, 2400});
    controller.set_viewport(ui::mobile_viewport());
    controller.set_input_mode(ui::InputMode::Touch);
    controller.bind_director(&session.director());
  }

  [[nodiscard]] std::string current_id() const {
    const core::PresetMetadata* preset = session.director().current_preset();
    return preset == nullptr ? std::string() : preset->id;
  }
  // One second of frames at 60 FPS.
  void advance_second() {
    for (int i = 0; i < 60; ++i) {
      session.tick({0, 1080, 2400});
    }
    controller.tick(1.0);
  }
  [[nodiscard]] std::vector<AccessibilityNode> nodes() const {
    return accessibility_nodes(controller.layout());
  }
};

const AccessibilityNode* find(const std::vector<AccessibilityNode>& nodes, std::string_view id) {
  const auto it = std::find_if(nodes.begin(), nodes.end(), [id](const AccessibilityNode& node) {
    return node.widget_id == id;
  });
  return it == nodes.end() ? nullptr : &*it;
}

const ui::WidgetBox& widget(const ui::LayoutResult& layout, std::string_view id) {
  for (const ui::WidgetBox& w : layout.widgets) {
    if (w.id == id && w.visible) {
      return w;
    }
  }
  FAIL("widget not found: " << id);
  return layout.widgets.front();
}

} // namespace

TEST_CASE("virtual ids are stable, distinct, and never View.NO_ID", "[android][a11y]") {
  CHECK(accessibility_virtual_id("next") == accessibility_virtual_id("next"));
  CHECK(accessibility_virtual_id("next") != accessibility_virtual_id("prev"));
  for (const std::string_view id : {"", "next", "prev", "favorite", "a11y_visual"}) {
    CHECK(accessibility_virtual_id(id) >= 0);
  }
}

TEST_CASE("hidden controls expose one node that shows them", "[android][a11y]") {
  Rig rig;
  REQUIRE_FALSE(rig.controller.state().overlay_visible());
  const std::vector<AccessibilityNode> nodes = rig.nodes();
  REQUIRE(nodes.size() == 1U);
  CHECK(nodes[0].label == "Show controls");
  CHECK(nodes[0].role == AccessibilityRole::Button);
  CHECK(nodes[0].actions == kAccessibilityClick);
  CHECK(nodes[0].bounds.right == 1080);
  CHECK(nodes[0].bounds.bottom == 2400);

  perform_accessibility_action(rig.controller, nodes[0].widget_id, AccessibilityAction::Click);
  CHECK(rig.controller.state().screen == ui::UiScreen::Controls);
}

TEST_CASE("the screen reader reads the controls in the same order in every shape",
          "[android][a11y]") {
  Rig rig;
  rig.controller.dispatch(ui::UiAction::ShowOverlay);
  for (const ui::Viewport& vp : {ui::mobile_viewport(), ui::landscape_phone_viewport(),
                                 ui::foldable_viewport(), ui::tv_viewport()}) {
    INFO(vp.name);
    rig.controller.set_viewport(vp);
    std::vector<std::string> order;
    for (const AccessibilityNode& node : accessibility_nodes(rig.controller.layout())) {
      if (node.role == AccessibilityRole::Button) {
        order.push_back(node.widget_id);
      }
    }
    CHECK(order == std::vector<std::string>{"hide", "favorite", "presets_drawer", "prev",
                                            "play_pause_lock", "next", "more", "mood"});
  }
}

TEST_CASE("a short library still reads its title, then the chips, then Close", "[android][a11y]") {
  Rig rig;
  rig.controller.dispatch(ui::UiAction::OpenScreen, {.screen = ui::UiScreen::Library});
  for (const ui::Viewport& vp :
       {ui::landscape_phone_viewport(), ui::Viewport{"phone_w", 800, 360, 1.0F, false}}) {
    INFO(vp.name);
    rig.controller.set_viewport(vp);
    const std::vector<AccessibilityNode> nodes = accessibility_nodes(rig.controller.layout());
    const AccessibilityNode* title = find(nodes, "library_header");
    const AccessibilityNode* chip = find(nodes, "library_chip_all");
    const AccessibilityNode* close = find(nodes, "close");
    REQUIRE(title != nullptr);
    REQUIRE(chip != nullptr);
    REQUIRE(close != nullptr);
    CHECK(title < chip);
    CHECK(chip < close);
    CHECK(title->bounds.right <= chip->bounds.left);
  }
}

TEST_CASE("controls map to labeled buttons with bounds and actions", "[android][a11y]") {
  Rig rig;
  rig.controller.dispatch(ui::UiAction::ShowOverlay);
  const ui::LayoutResult layout = rig.controller.layout();
  const std::vector<AccessibilityNode> nodes = accessibility_nodes(layout);

  for (const std::string_view id :
       {"hide", "favorite", "prev", "next", "play_pause_lock", "more", "presets_drawer", "mood"}) {
    INFO(id);
    const AccessibilityNode* node = find(nodes, id);
    REQUIRE(node != nullptr);
    const ui::WidgetBox& w = widget(layout, id);
    CHECK(node->virtual_id == accessibility_virtual_id(id));
    CHECK(node->role == AccessibilityRole::Button);
    if (id != "mood") { // Its countdown is left out; see below.
      CHECK(node->label == w.accessible_label);
    }
    CHECK_FALSE(node->label.empty());
    CHECK(node->actions == (kAccessibilityClick | kAccessibilityFocus));
    CHECK(node->bounds.left == static_cast<int>(w.rect.x));
    CHECK(node->bounds.top == static_cast<int>(w.rect.y));
    CHECK(node->bounds.right == static_cast<int>(w.rect.x + w.rect.w));
    CHECK(node->bounds.bottom == static_cast<int>(w.rect.y + w.rect.h));
  }
  // The title is read on its own; the texts inside the mood button are part of it.
  const AccessibilityNode* title = find(nodes, "preset_title");
  REQUIRE(title != nullptr);
  CHECK(title->role == AccessibilityRole::Text);
  CHECK(title->actions == 0U);
  CHECK(find(nodes, "mood_name") == nullptr);
  CHECK(find(nodes, "mood_detail") == nullptr);
  // Panels and decorations without text are not nodes.
  CHECK(find(nodes, "transport_dock") == nullptr);
  CHECK(find(nodes, "a11y_visual") == nullptr);
}

TEST_CASE("labels leave the countdown out", "[android][a11y]") {
  Rig rig;
  rig.controller.dispatch(ui::UiAction::ShowOverlay);
  const ui::LayoutResult layout = rig.controller.layout();
  const std::vector<AccessibilityNode> first = accessibility_nodes(layout);
  const AccessibilityNode* mood = find(first, "mood");
  REQUIRE(mood != nullptr);
  CHECK(mood->label == "What plays next: Everything");

  // A second later the countdown moved, but the nodes are the same, so TalkBack hears nothing new.
  const std::string before = widget(layout, "mood_detail").label;
  rig.advance_second();
  REQUIRE(widget(rig.controller.layout(), "mood_detail").label != before);
  CHECK(rig.nodes() == first);
}

TEST_CASE("the TV panel reads its mood without the dot or the running countdown",
          "[android][a11y]") {
  Rig rig;
  rig.controller.set_viewport(ui::tv_viewport());
  rig.controller.set_input_mode(ui::InputMode::DPad);
  rig.controller.dispatch(ui::UiAction::ShowOverlay);
  std::vector<AccessibilityNode> nodes = rig.nodes();
  CHECK(find(nodes, "mood_name")->label == "Everything");
  CHECK(find(nodes, "mood_detail") == nullptr);
  CHECK(find(nodes, "mood_separator") == nullptr);

  rig.controller.dispatch(ui::UiAction::ToggleLock);
  nodes = rig.nodes();
  CHECK(find(nodes, "mood_detail")->label == "Staying");
  CHECK(find(nodes, "mood")->label == "What plays next: Everything, staying");
}

TEST_CASE("the screen reader speaks Italian with the UI", "[android][a11y][language]") {
  Rig rig;
  rig.controller.set_language(ui::Language::Italian);
  CHECK(rig.nodes().at(0).label == "Mostra i comandi");
  rig.controller.dispatch(ui::UiAction::ShowOverlay);
  CHECK(find(rig.nodes(), "mood")->label == "Prossimi visual: Tutti");
  CHECK(find(rig.nodes(), "play_pause_lock")->label == "Resta su questo visual");
  rig.controller.dispatch(ui::UiAction::ToggleLock);
  CHECK(find(rig.nodes(), "mood")->label == "Prossimi visual: Tutti, fermo");
  CHECK(find(rig.nodes(), "play_pause_lock")->label == "Riprendi a cambiare visual");
}

TEST_CASE("states follow the widgets", "[android][a11y]") {
  Rig rig;
  rig.controller.dispatch(ui::UiAction::ShowOverlay);
  CHECK_FALSE(find(rig.nodes(), "play_pause_lock")->selected);
  rig.controller.dispatch(ui::UiAction::ToggleLock);
  const ui::LayoutResult layout = rig.controller.layout();
  CHECK(find(accessibility_nodes(layout), "play_pause_lock")->selected ==
        widget(layout, "play_pause_lock").active);

  // A liked visual reads as selected, like Stay while on.
  CHECK_FALSE(find(rig.nodes(), "favorite")->selected);
  rig.controller.dispatch(ui::UiAction::ToggleFavorite);
  CHECK(find(rig.nodes(), "favorite")->selected);
}

TEST_CASE("click runs the same action as a tap", "[android][a11y]") {
  Rig rig;
  rig.controller.dispatch(ui::UiAction::ShowOverlay);
  const std::string first = rig.current_id();
  perform_accessibility_action(rig.controller, "next", AccessibilityAction::Click);
  CHECK(rig.current_id() != first);
  perform_accessibility_action(rig.controller, "prev", AccessibilityAction::Click);
  CHECK(rig.current_id() == first);

  perform_accessibility_action(rig.controller, "favorite", AccessibilityAction::Click);
  CHECK(rig.session.director().current_preset()->favorite);
  perform_accessibility_action(rig.controller, "play_pause_lock", AccessibilityAction::Click);
  CHECK(rig.controller.state().locked);

  perform_accessibility_action(rig.controller, "presets_drawer", AccessibilityAction::Click);
  REQUIRE(rig.controller.state().screen == ui::UiScreen::Library);
  const std::vector<AccessibilityNode> library = rig.nodes();
  const auto card = std::find_if(library.begin(), library.end(), [](const AccessibilityNode& n) {
    return ui::library_card_index(n.widget_id).has_value();
  });
  REQUIRE(card != library.end());
  CHECK(card->role == AccessibilityRole::Button);
  perform_accessibility_action(rig.controller, card->widget_id, AccessibilityAction::Click);
  CHECK(rig.controller.state().screen != ui::UiScreen::Library);

  // Unknown or stale ids do nothing.
  const std::string now = rig.current_id();
  perform_accessibility_action(rig.controller, "no_such_widget", AccessibilityAction::Click);
  CHECK(rig.current_id() == now);
}

TEST_CASE("focus moves the UI focus without the ring", "[android][a11y]") {
  Rig rig;
  rig.controller.dispatch(ui::UiAction::ShowOverlay);
  perform_accessibility_action(rig.controller, "next", AccessibilityAction::Focus);
  CHECK(rig.controller.state().focused_id == "next");
  CHECK_FALSE(rig.controller.layout().focus_visible);
  // Text cannot take the UI focus.
  perform_accessibility_action(rig.controller, "preset_title", AccessibilityAction::Focus);
  CHECK(rig.controller.state().focused_id == "next");
}

TEST_CASE("scroll actions scroll the library and settings and step the slider", "[android][a11y]") {
  Rig rig(40);
  rig.controller.dispatch(ui::UiAction::OpenScreen, {.screen = ui::UiScreen::Library});
  // The library opens scrolled to the current visual; start from the top.
  while (perform_accessibility_action(rig.controller, "a11y_library_grid",
                                      AccessibilityAction::ScrollBackward),
         rig.controller.state().library_scroll_offset > 0.0F) {
  }
  std::vector<AccessibilityNode> nodes = rig.nodes();
  CHECK(widget(rig.controller.layout(), "sheet_scroll_thumb").visible);
  CHECK(find(nodes, "sheet_scroll_track") == nullptr);
  CHECK(find(nodes, "sheet_scroll_thumb") == nullptr);
  const AccessibilityNode* grid = find(nodes, "a11y_library_grid");
  REQUIRE(grid != nullptr);
  CHECK(grid->role == AccessibilityRole::List);
  CHECK(grid->actions == kAccessibilityScrollForward);
  perform_accessibility_action(rig.controller, "a11y_library_grid",
                               AccessibilityAction::ScrollForward);
  CHECK(rig.controller.state().library_scroll_offset > 0.0F);
  CHECK(find(rig.nodes(), "a11y_library_grid")->actions ==
        (kAccessibilityScrollForward | kAccessibilityScrollBackward));
  perform_accessibility_action(rig.controller, "a11y_library_grid",
                               AccessibilityAction::ScrollBackward);
  CHECK(rig.controller.state().library_scroll_offset == 0.0F);

  rig.controller.dispatch(ui::UiAction::CloseScreen);
  rig.controller.dispatch(ui::UiAction::OpenScreen, {.screen = ui::UiScreen::Settings});
  REQUIRE(rig.controller.state().screen == ui::UiScreen::Settings);
  nodes = rig.nodes();
  if (const AccessibilityNode* settings = find(nodes, "a11y_settings")) {
    perform_accessibility_action(rig.controller, "a11y_settings",
                                 AccessibilityAction::ScrollForward);
    CHECK(rig.controller.state().settings_scroll_offset > 0.0F);
    CHECK(settings->role == AccessibilityRole::List);
  }
  // Bring the slider back on screen, then step it.
  for (int i = 0; i < 10 && find(rig.nodes(), "settings_bass_slider") == nullptr; ++i) {
    perform_accessibility_action(rig.controller, "a11y_settings",
                                 AccessibilityAction::ScrollBackward);
  }
  nodes = rig.nodes();
  const AccessibilityNode* slider = find(nodes, "settings_bass_slider");
  REQUIRE(slider != nullptr);
  CHECK(slider->role == AccessibilityRole::Slider);
  CHECK((slider->actions & kAccessibilityClick) == 0U);
  const int before = rig.controller.settings().bass_reaction_percent;
  perform_accessibility_action(rig.controller, "settings_bass_slider",
                               AccessibilityAction::ScrollForward);
  CHECK(rig.controller.settings().bass_reaction_percent == before + 10);
  perform_accessibility_action(rig.controller, "settings_bass_slider",
                               AccessibilityAction::ScrollBackward);
  CHECK(rig.controller.settings().bass_reaction_percent == before);
  perform_accessibility_action(rig.controller, "settings_bass_slider", AccessibilityAction::Click);
  CHECK(rig.controller.settings().bass_reaction_percent == before);
}

TEST_CASE("Listening to is a list that scrolls while its rows do not fit", "[android][a11y]") {
  Rig rig;
  ui::Viewport viewport = ui::landscape_phone_viewport();
  viewport.height = 600;
  rig.controller.set_viewport(viewport);
  rig.controller.set_input_mode(ui::InputMode::Touch);
  rig.controller.set_microphone_supported(true);
  rig.controller.dispatch(ui::UiAction::OpenScreen, {.screen = ui::UiScreen::SoundSource});
  const std::vector<AccessibilityNode> nodes = rig.nodes();
  const AccessibilityNode* list = find(nodes, "a11y_settings");
  REQUIRE(list != nullptr);
  CHECK(list->label == "Listening to");
  CHECK(list->actions == kAccessibilityScrollForward);
  while (rig.controller.state().sound_source_scroll_offset <
         rig.controller.layout().settings_scroll.max_scroll) {
    const float before = rig.controller.state().sound_source_scroll_offset;
    perform_accessibility_action(rig.controller, "a11y_settings",
                                 AccessibilityAction::ScrollForward);
    REQUIRE(rig.controller.state().sound_source_scroll_offset > before);
  }
  CHECK(find(rig.nodes(), "sound_demo_beat") != nullptr);
  CHECK(find(rig.nodes(), "a11y_settings")->actions == kAccessibilityScrollBackward);
}

TEST_CASE("every drawer reads its title, then Close, scrolls, and closes without a drag",
          "[android][a11y][drawer]") {
  for (const ui::Viewport& vp : {ui::mobile_viewport(), ui::landscape_phone_viewport(),
                                 ui::foldable_viewport(), ui::tablet_viewport()}) {
    for (const auto& [screen, title] : {std::pair{ui::UiScreen::Library, "Library"},
                                        std::pair{ui::UiScreen::Mood, "What plays next"},
                                        std::pair{ui::UiScreen::Settings, "Settings"},
                                        std::pair{ui::UiScreen::SoundSource, "Listening to"},
                                        std::pair{ui::UiScreen::About, "About"}}) {
      INFO(vp.name << " " << title);
      Rig rig(40);
      rig.controller.set_viewport(vp);
      rig.controller.dispatch(ui::UiAction::OpenScreen, {.screen = screen});
      std::vector<AccessibilityNode> nodes = rig.nodes();
      std::vector<std::string> labels;
      for (const AccessibilityNode& node : nodes) {
        CHECK(node.widget_id != "drawer_handle"); // Nothing to press, so nothing to read.
        if (node.role != AccessibilityRole::List) {
          labels.push_back(node.label);
        }
      }
      REQUIRE(labels.size() > 2U);
      CHECK(labels[0] == title);
      const bool chips_first = screen == ui::UiScreen::Library && vp.name == "phone_landscape";
      if (!chips_first) { // There they lie between the two.
        CHECK(labels[1] == "Close");
      }
      const ui::LayoutResult layout = rig.controller.layout();
      if (layout.settings_scroll.max_scroll > 0.0F) {
        perform_accessibility_action(rig.controller, "a11y_settings",
                                     AccessibilityAction::ScrollForward);
        CHECK(rig.controller.layout().settings_scroll.scroll_offset > 0.0F);
      }
      perform_accessibility_action(rig.controller, "close", AccessibilityAction::Click);
      CHECK(rig.controller.state().screen == ui::UiScreen::Controls);
    }
  }
}

TEST_CASE("an inactive bridge costs nothing and changes nothing", "[android][a11y]") {
  Rig rig;
  AccessibilityBridge bridge;
  bridge.queue_action(accessibility_virtual_id("a11y_visual"), AccessibilityAction::Click);
  const AccessibilityBridge::Update update = bridge.update(rig.controller);
  CHECK_FALSE(update.nodes_changed);
  CHECK(update.announcement.empty());
  CHECK(bridge.apply_actions(rig.controller).empty());
  CHECK(bridge.nodes().empty());
  CHECK_FALSE(rig.controller.screen_reader_active());
  CHECK_FALSE(rig.controller.state().overlay_visible());
}

TEST_CASE("an active screen reader keeps the controls open", "[android][a11y]") {
  Rig rig;
  AccessibilityBridge bridge;
  bridge.set_active(true);
  AccessibilityBridge::Update update = bridge.update(rig.controller);
  CHECK(update.nodes_changed);
  CHECK(rig.controller.state().screen == ui::UiScreen::Controls);
  CHECK(find(bridge.nodes(), "next") != nullptr);

  rig.controller.tick(60.0);
  CHECK(rig.controller.state().overlay_visible());

  // Without it, the usual 5 s auto-hide comes back.
  bridge.set_active(false);
  update = bridge.update(rig.controller);
  CHECK(update.nodes_changed);
  CHECK(bridge.nodes().empty());
  rig.controller.tick(5.1);
  CHECK_FALSE(rig.controller.state().overlay_visible());
}

TEST_CASE("a restarted app keeps the screen reader state", "[android][a11y]") {
  AccessibilityBridge bridge;
  bridge.set_active(true);
  {
    Rig first;
    (void)bridge.update(first.controller);
    CHECK(first.controller.screen_reader_active());
    CHECK_FALSE(bridge.nodes().empty());
  }

  // The app restarts in the same process: TalkBack is still on, the controller is new.
  bridge.reset();
  CHECK(bridge.active());
  CHECK(bridge.nodes().empty());
  Rig second;
  CHECK_FALSE(second.controller.screen_reader_active());
  const AccessibilityBridge::Update update = bridge.update(second.controller);
  CHECK(update.nodes_changed);
  CHECK(second.controller.screen_reader_active());
  CHECK(find(bridge.nodes(), "next") != nullptr);
  second.controller.tick(60.0);
  CHECK(second.controller.state().overlay_visible());
}

TEST_CASE("queued actions run on the next frame", "[android][a11y]") {
  Rig rig;
  AccessibilityBridge bridge;
  bridge.set_active(true);
  (void)bridge.update(rig.controller);
  const std::string first = rig.current_id();
  bridge.queue_action(accessibility_virtual_id("next"), AccessibilityAction::Click);
  bridge.queue_action(12345, AccessibilityAction::Click); // Not a node: ignored.
  CHECK(rig.current_id() == first);
  (void)bridge.apply_actions(rig.controller);
  CHECK(rig.current_id() != first);
}

TEST_CASE("hiding a screen offers Show controls from the first frame", "[android][a11y]") {
  Rig rig;
  rig.controller.dispatch(ui::UiAction::ShowOverlay);
  rig.controller.tick(1.0);
  rig.controller.dispatch(ui::UiAction::OpenScreen, {.screen = ui::UiScreen::NoSound});
  if (GENERATE(false, true)) {
    rig.controller.dispatch(ui::UiAction::CloseScreen);
  }
  rig.controller.tick(1.0);
  rig.controller.dispatch(ui::UiAction::HideOverlay);
  REQUIRE(rig.controller.state().has_leaving());
  const std::vector<AccessibilityNode> nodes = rig.nodes();
  REQUIRE(nodes.size() == 1U);
  CHECK(nodes[0].label == "Show controls");
}

TEST_CASE("Show controls stays below what floats over the bare visual", "[android][a11y]") {
  ui::UiState state;
  std::string_view text;
  SECTION("message") {
    state.message = ui::UiMessage::Hidden;
    state.custom_message = "Hidden: Sphere";
    text = "message_text";
  }
  SECTION("performance readout") {
    state.show_performance = true;
    text = "perf_text";
  }
  SECTION("start hint") {
    state.start_hint = true;
  }
  const ui::Viewport viewport = state.start_hint ? ui::tv_viewport() : ui::mobile_viewport();
  const std::vector<AccessibilityNode> nodes =
      accessibility_nodes(ui::compute_layout(state, viewport, ui::default_input_mode(viewport)));
  REQUIRE(nodes.size() > 1U);
  // The bridge picks the last node under a finger, so the others win where they are.
  CHECK(nodes[0].label == "Show controls");
  if (!text.empty()) {
    CHECK(find(nodes, text) != nullptr);
  }
  CHECK((find(nodes, "undo") != nullptr) == (state.message == ui::UiMessage::Hidden));

  // An open screen offers it no more.
  state.screen = ui::UiScreen::Mood;
  for (const AccessibilityNode& node :
       accessibility_nodes(ui::compute_layout(state, viewport, ui::default_input_mode(viewport)))) {
    CHECK(node.label != "Show controls");
  }
}

TEST_CASE("messages are announced once, the countdown never", "[android][a11y]") {
  Rig rig;
  AccessibilityBridge bridge;
  bridge.set_active(true);
  (void)bridge.update(rig.controller);

  rig.controller.dispatch(ui::UiAction::HideVisual);
  AccessibilityBridge::Update update = bridge.update(rig.controller);
  const std::string first = update.announcement;
  CHECK(first.starts_with("Hidden: "));
  CHECK(bridge.update(rig.controller).announcement.empty());
  // Hiding the next one while the message still shows says which one.
  rig.controller.dispatch(ui::UiAction::HideVisual);
  update = bridge.update(rig.controller);
  CHECK(update.announcement.starts_with("Hidden: "));
  CHECK(update.announcement != first);

  // Time passes and the countdown changes: no announcement, no node change.
  for (int i = 0; i < 7; ++i) {
    rig.advance_second();
  }
  (void)bridge.update(rig.controller);
  for (int i = 0; i < 3; ++i) {
    rig.advance_second();
    update = bridge.update(rig.controller);
    CHECK(update.announcement.empty());
    CHECK_FALSE(update.nodes_changed);
  }

  perform_accessibility_action(rig.controller, "favorite", AccessibilityAction::Click);
  CHECK(bridge.update(rig.controller).announcement == "Liked. It will come up more often");
}

TEST_CASE("status messages such as import results are announced", "[android][a11y]") {
  Rig rig;
  AccessibilityBridge bridge;
  bridge.set_active(true);
  (void)bridge.update(rig.controller);

  rig.controller.show_status_message("Added 2 visuals");
  CHECK(bridge.update(rig.controller).announcement == "Added 2 visuals");
  CHECK(bridge.update(rig.controller).announcement.empty());
  // A second result while the first still shows is a new announcement.
  rig.controller.show_status_message("Exported 3 visuals");
  CHECK(bridge.update(rig.controller).announcement == "Exported 3 visuals");
  // So is the same result again, such as a retried import.
  rig.controller.show_status_message("Exported 3 visuals");
  CHECK(bridge.update(rig.controller).announcement == "Exported 3 visuals");
  CHECK(bridge.update(rig.controller).announcement.empty());
}

TEST_CASE("Restore all is announced, and its Undo is a button", "[android][a11y]") {
  Rig rig;
  rig.controller.dispatch(ui::UiAction::HideVisual);
  rig.controller.dispatch(ui::UiAction::OpenScreen, {.screen = ui::UiScreen::Settings});
  AccessibilityBridge bridge;
  bridge.set_active(true);
  (void)bridge.update(rig.controller);
  rig.controller.dispatch(ui::UiAction::UnhideAll);
  CHECK(bridge.update(rig.controller).announcement == "Restored 1 visual");
  const std::vector<AccessibilityNode> nodes = rig.nodes();
  const AccessibilityNode* undo = find(nodes, "undo");
  REQUIRE(undo != nullptr);
  CHECK(undo->role == AccessibilityRole::Button);
  CHECK(find(nodes, "message") == nullptr);
  perform_accessibility_action(rig.controller, "undo", AccessibilityAction::Click);
  CHECK(rig.controller.state().hidden_count == 1U);
  CHECK(rig.controller.state().screen == ui::UiScreen::Settings);
}

TEST_CASE("the screen reader hides a visual and restores it from the Hidden list",
          "[android][a11y][hidden]") {
  Rig rig;
  AccessibilityBridge bridge;
  bridge.set_active(true);
  (void)bridge.update(rig.controller);
  const std::string visual = rig.controller.state().visual_id;
  const std::string title = rig.controller.state().title;
  CHECK(find(rig.nodes(), "hide")->label == "Never show this preset again");
  perform_accessibility_action(rig.controller, "hide", AccessibilityAction::Click);
  CHECK(bridge.update(rig.controller).announcement == "Hidden: " + title);

  rig.controller.dispatch(ui::UiAction::OpenScreen, {.screen = ui::UiScreen::Library});
  perform_accessibility_action(rig.controller, "library_chip_hidden", AccessibilityAction::Click);
  const std::string playing = rig.controller.state().visual_id;
  std::vector<AccessibilityNode> nodes = rig.nodes();
  CHECK(find(nodes, "library_chip_hidden")->label == "Hidden, 1 visual");
  CHECK(find(nodes, "library_restore_all")->label == "Restore all");
  CHECK(find(nodes, "library_card_0")->label.starts_with("Restore, " + title));
  perform_accessibility_action(rig.controller, "library_card_0", AccessibilityAction::Click);
  CHECK(bridge.update(rig.controller).announcement == "Restored: " + title);
  CHECK(rig.controller.state().screen == ui::UiScreen::Library);
  CHECK(rig.controller.state().visual_id == playing); // It did not start to play.
  nodes = rig.nodes();
  CHECK(find(nodes, "library_card_0") == nullptr);
  REQUIRE(find(nodes, "undo") != nullptr);
  perform_accessibility_action(rig.controller, "undo", AccessibilityAction::Click);
  CHECK(find(rig.nodes(), "library_card_0") != nullptr);
}

TEST_CASE("settings buttons and switches carry their row", "[android][a11y]") {
  Rig rig;
  rig.controller.dispatch(ui::UiAction::OpenScreen, {.screen = ui::UiScreen::Settings});
  const std::vector<AccessibilityNode> nodes = rig.nodes();

  const AccessibilityNode* mood = find(nodes, "settings_mood");
  REQUIRE(mood != nullptr);
  CHECK(mood->label == "What plays next, Everything, every 20 s, Change");
  const AccessibilityNode* skip = find(nodes, "settings_skip_flashing");
  REQUIRE(skip != nullptr);
  CHECK(skip->label == "Skip flashing visuals, off, Leaves out most fast, strobing ones");
  // The texts the switch row covers are part of it, not nodes of their own.
  CHECK(find(nodes, "settings_skip_flashing_subtitle") == nullptr);
}

TEST_CASE("wrapped, scrolled and cut text never leaks into another label", "[android][a11y]") {
  for (const ui::Viewport& vp :
       {ui::mobile_viewport(), ui::large_text_phone_viewport(), ui::narrow_phone_viewport()}) {
    Rig rig;
    rig.controller.set_viewport(vp);
    rig.controller.dispatch(ui::UiAction::OpenScreen, {.screen = ui::UiScreen::Settings});
    for (int i = 0; i < 20; ++i) {
      const std::vector<AccessibilityNode> nodes = rig.nodes();
      for (const AccessibilityNode& node : nodes) {
        INFO(node.widget_id << ": " << node.label);
        // A wrapped subtitle is read once, whole, as part of its row.
        CHECK(node.widget_id.find("_subtitle") == std::string::npos);
      }
      if (const AccessibilityNode* skip = find(nodes, "settings_skip_flashing")) {
        CHECK(skip->label == "Skip flashing visuals, off, Leaves out most fast, strobing ones");
      }
      if (const AccessibilityNode* close = find(nodes, "close")) {
        CHECK(close->label == "Close");
      }
      perform_accessibility_action(rig.controller, "a11y_settings",
                                   AccessibilityAction::ScrollForward);
    }
  }

  // A cut-off name drawn on a library card is not read after the card's own label.
  std::vector<core::PresetMetadata> presets = test_presets(2);
  presets[0].name = "Geiss - Reaction Diffusion 20 with a name far too long for any card";
  ports::FixedClock clock;
  contract::NullVisualizerEngine engine;
  hosts::desktop::BuiltinPresetRepository repository(presets);
  app::Session session{clock, nullptr, &engine, &repository};
  session.start();
  session.tick({0, 1080, 2400});
  DesktopController controller;
  controller.set_viewport(ui::mobile_viewport());
  controller.set_input_mode(ui::InputMode::Touch);
  controller.bind_director(&session.director());
  controller.dispatch(ui::UiAction::OpenScreen, {.screen = ui::UiScreen::Library});
  bool seen = false;
  for (const AccessibilityNode& node : accessibility_nodes(controller.layout())) {
    if (node.label.find("Geiss") == std::string::npos) {
      continue;
    }
    INFO(node.widget_id << ": " << node.label);
    seen = true;
    CHECK(node.label.find("Geiss", node.label.find("Geiss") + 1U) == std::string::npos);
  }
  CHECK(seen);
}

TEST_CASE("the library opens with the screen reader's selected chip on the pool's",
          "[android][a11y]") {
  Rig rig(12);
  rig.controller.dispatch(ui::UiAction::OpenScreen, {.screen = ui::UiScreen::Library});
  {
    const std::vector<AccessibilityNode> nodes = rig.nodes();
    REQUIRE(find(nodes, "library_chip_all") != nullptr);
    CHECK(find(nodes, "library_chip_all")->selected);
    CHECK_FALSE(find(nodes, "library_chip_flow")->selected);
  }
  rig.controller.dispatch(ui::UiAction::CloseScreen);
  REQUIRE(rig.session.director().set_pool(core::PlaybackPool::Flow));
  rig.controller.tick(0.0);
  rig.controller.dispatch(ui::UiAction::OpenScreen, {.screen = ui::UiScreen::Library});
  const std::vector<AccessibilityNode> nodes = rig.nodes();
  REQUIRE(find(nodes, "library_chip_flow") != nullptr);
  CHECK(find(nodes, "library_chip_flow")->selected);
  CHECK_FALSE(find(nodes, "library_chip_all")->selected);
}
