#include "shell/message_queue.hpp"

#include <algorithm>
#include <utility>

namespace spectrae::shell {
namespace {

using ui::UiAction;
using ui::UiMessage;

constexpr double kHeartSeconds = 0.7;
constexpr double kDoublePressSeconds = 0.4;

} // namespace

void MessageQueue::show(UiMessage message) {
  if (message == UiMessage::Liked) {
    heart_left_ = kHeartSeconds;
  }
  if (ui::offers_undo(message_) && !ui::offers_undo(message)) {
    return; // Only another Undo takes Undo away before its time is up.
  }
  text_.clear();
  message_ = message;
  message_left_ = ui::message_seconds(message);
}

void MessageQueue::show_undo(UiMessage message, std::string text, std::vector<std::string> ids) {
  show(message);
  text_ = std::move(text);
  undo_ids_ = std::move(ids);
  ++serial_; // News, although the message may stay the same kind.
}

void MessageQueue::status(std::string text) {
  if (text.empty()) {
    return;
  }
  if (ui::offers_undo(message_)) {
    pending_status_ = std::move(text);
    return;
  }
  show(UiMessage::Custom);
  text_ = std::move(text);
  ++serial_;
}

void MessageQueue::flush_status() {
  if (message_ == UiMessage::None && !pending_status_.empty()) {
    status(std::exchange(pending_status_, {}));
  }
}

void MessageQueue::clear() {
  message_ = UiMessage::None;
  text_.clear();
  message_left_ = 0.0;
  heart_left_ = 0.0;
}

bool MessageQueue::tick(double dt_seconds) {
  const double dt = dt_seconds > 0.0 ? dt_seconds : 0.0; // Also for NaN.
  heart_left_ = std::max(heart_left_ - dt, 0.0);
  message_left_ -= dt;
  if (message_ == UiMessage::None || message_left_ > 0.0) {
    return false;
  }
  const double heart_left = heart_left_; // A heart started late outlives the message.
  clear();
  heart_left_ = heart_left;
  return true;
}

bool MessageQueue::blocks_press(UiAction action) const {
  const bool repeats = (action == UiAction::HideVisual && message_ == UiMessage::Hidden) ||
                       (action == UiAction::RestoreVisual && message_ == UiMessage::Restored);
  return repeats && message_left_ > ui::message_seconds(message_) - kDoublePressSeconds;
}

void MessageQueue::focus_undo(ui::UiState& state, ui::InputMode input_mode) {
  if (input_mode == ui::InputMode::DPad) {
    state.focused_id = "undo";
  }
}

bool MessageQueue::leave_undo(ui::UiState& state) {
  if (state.focused_id != "undo") {
    return false;
  }
  state.focused_id.clear();
  if (state.screen != ui::UiScreen::Settings) {
    return false;
  }
  // The row it came from, or the next one once that has nothing left to restore.
  state.focused_id = state.hidden_count > 0U ? "settings_restore_hidden" : "settings_performance";
  return true;
}

} // namespace spectrae::shell
