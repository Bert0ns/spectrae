#pragma once

#include "hosts/desktop/desktop_controller.hpp"
#include "ui/layout.hpp"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace spectrae::hosts::android {

// What a screen reader node is, for TalkBack's sake. The Kotlin bridge maps each to a widget class.
enum class AccessibilityRole : std::uint8_t {
  Button,
  Text,
  Slider,
  List, // A scrollable area: the library grid, its filter chips, or the Settings panel.
};

// The actions a node offers, as bits.
enum AccessibilityActionBits : std::uint32_t {
  kAccessibilityClick = 1U << 0U,
  kAccessibilityFocus = 1U << 1U,
  kAccessibilityScrollForward = 1U << 2U,
  kAccessibilityScrollBackward = 1U << 3U,
};

enum class AccessibilityAction : std::uint8_t {
  Click,
  Focus,
  ScrollForward,
  ScrollBackward,
};

// Viewport pixels, as Android's Rect: right and bottom are exclusive.
struct PixelBounds {
  int left = 0;
  int top = 0;
  int right = 0;
  int bottom = 0;

  bool operator==(const PixelBounds&) const = default;
};

// One virtual view under the SDL surface.
struct AccessibilityNode {
  int virtual_id = 0; // Stable for a widget id across layouts.
  std::string widget_id;
  std::string label;
  AccessibilityRole role = AccessibilityRole::Text;
  bool selected = false; // The widget is on or chosen (`WidgetBox::active`).
  bool focused = false;  // The UI focus (TV) is on it.
  PixelBounds bounds{};
  std::uint32_t actions = 0; // AccessibilityActionBits.

  bool operator==(const AccessibilityNode&) const = default;
};

// The id of the virtual view for `widget_id`: a non-negative hash, never View.NO_ID (-1).
[[nodiscard]] int accessibility_virtual_id(std::string_view widget_id) noexcept;

// The nodes of a layout, in drawing order:
// - every visible widget a tap can trigger, labeled by its `accessible_label`, else its text;
// - every visible line of text that is not part of such a widget and names no focus owner;
// - the scrollable areas that can scroll;
// - with nothing on screen, one node covering the visual that shows the controls.
// Countdowns ("next in 12 s") are left out of every label, so they never change what is read.
[[nodiscard]] std::vector<AccessibilityNode> accessibility_nodes(const ui::LayoutResult& layout);

// Applies a screen reader action to the node `widget_id` through the controller, the same UiAction
// path a tap, a D-pad focus move, or a drag takes. Unknown ids and unsupported actions do nothing.
desktop::HostRequest perform_accessibility_action(desktop::DesktopController& controller,
                                                  std::string_view widget_id,
                                                  AccessibilityAction action);

// What TalkBack says when `message` appears: its text. Nothing for no message.
[[nodiscard]] std::string announcement_text(ui::UiMessage message, ui::InputMode mode);

// Connects the UI on SDL's thread with Android's accessibility framework on the UI thread. While no
// screen reader is active, update() and apply_actions() return at once and nothing is laid out.
class AccessibilityBridge {
public:
  struct Update {
    bool nodes_changed = false;
    std::string announcement; // Empty for none.
  };

  // UI thread.
  void set_active(bool active) {
    active_.store(active, std::memory_order_release);
  }
  [[nodiscard]] bool active() const {
    return active_.load(std::memory_order_acquire);
  }
  [[nodiscard]] std::vector<AccessibilityNode> nodes() const;
  void queue_action(int virtual_id, AccessibilityAction action);

  // SDL's thread, once per frame: tells the controller whether a screen reader runs, applies the
  // queued actions, and refreshes the nodes when the overlay changed. The host handles the
  // returned requests and tells the UI thread about the update when it is not empty.
  std::vector<desktop::HostRequest> apply_actions(desktop::DesktopController& controller);
  Update update(desktop::DesktopController& controller);

  // SDL's thread, when the app starts or quits: forgets everything tied to one DesktopController
  // (the nodes, queued actions, and what was last reported), so the next controller starts fresh.
  // Keeps active(): the screen reader outlives SDL's app instance, and its next update() hands
  // the new controller set_screen_reader_active(true).
  void reset();

private:
  struct Pending {
    int virtual_id = 0;
    AccessibilityAction action = AccessibilityAction::Click;
  };

  std::atomic<bool> active_{false};
  mutable std::mutex mutex_;
  std::vector<AccessibilityNode> nodes_;
  std::vector<Pending> pending_;

  // SDL's thread only.
  bool was_active_ = false;
  std::optional<std::uint64_t> seen_revision_;
  ui::UiMessage seen_message_ = ui::UiMessage::None;
  std::uint64_t seen_status_serial_ = 0;
};

} // namespace spectrae::hosts::android
