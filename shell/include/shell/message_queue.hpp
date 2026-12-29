#pragma once

#include "ui/ui_state.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace spectrae::shell {

// Which message shows, how long it stays, what waits behind an Undo, and what Undo acts on. Used on
// the host's render/input thread; time passes only through tick().
class MessageQueue {
public:
  // A message with no text of its own. While an Undo is offered it is dropped, but Liked still
  // starts the heart.
  void show(ui::UiMessage message);
  // Hidden or Restored, with its words and the visuals its Undo acts on. Replaces an older Undo.
  void show_undo(ui::UiMessage message, std::string text, std::vector<std::string> ids);
  // Words of its own. While an Undo is offered they wait, and only the newest ones are kept.
  void status(std::string text);
  // Shows the waiting status once nothing else is on screen.
  void flush_status();
  // Ends the message and the heart. A waiting status stays.
  void clear();
  // Returns true when the message ran out of time.
  bool tick(double dt_seconds);
  // True just after a Hidden or Restored message came up, for the action that brought it.
  [[nodiscard]] bool blocks_press(ui::UiAction action) const;

  // A remote gets to a new Undo at once.
  static void focus_undo(ui::UiState& state, ui::InputMode input_mode);
  // Takes the focus off an Undo that went away. Returns true when it moved to a Settings row, which
  // the caller scrolls into view.
  static bool leave_undo(ui::UiState& state);

  [[nodiscard]] ui::UiMessage message() const {
    return message_;
  }
  // Empty for a message the layout words itself.
  [[nodiscard]] const std::string& text() const {
    return text_;
  }
  // What the last Undo acts on, also once it is gone.
  [[nodiscard]] const std::vector<std::string>& undo_ids() const {
    return undo_ids_;
  }
  // Goes up with every Undo and status shown, so a repeated one still counts as new.
  [[nodiscard]] std::uint64_t serial() const {
    return serial_;
  }
  [[nodiscard]] bool heart() const {
    return heart_left_ > 0.0;
  }

private:
  ui::UiMessage message_ = ui::UiMessage::None;
  std::string text_;
  std::string pending_status_;
  std::vector<std::string> undo_ids_;
  std::uint64_t serial_ = 0;
  double message_left_ = 0.0;
  double heart_left_ = 0.0;
};

} // namespace spectrae::shell
