#include "shell/message_queue.hpp"

#include <catch2/catch_test_macros.hpp>

#include <limits>
#include <string>
#include <vector>

using spectrae::shell::MessageQueue;
using spectrae::ui::InputMode;
using spectrae::ui::UiAction;
using spectrae::ui::UiMessage;
using spectrae::ui::UiScreen;
using spectrae::ui::UiState;

TEST_CASE("each message stays for its own time", "[message_queue]") {
  MessageQueue queue;
  for (const UiMessage message :
       {UiMessage::Liked, UiMessage::Unliked, UiMessage::LikedPoolEmpty, UiMessage::MoodPoolEmpty,
        UiMessage::FirstRunHint, UiMessage::Hidden, UiMessage::Restored, UiMessage::Custom}) {
    queue.clear();
    queue.show(message);
    CHECK_FALSE(queue.tick(spectrae::ui::message_seconds(message) - 0.01));
    CHECK(queue.message() == message);
    CHECK(queue.tick(0.02));
    CHECK(queue.message() == UiMessage::None);
    CHECK_FALSE(queue.tick(1.0)); // It ends once.
  }
}

TEST_CASE("time that runs backwards or is not a number does not pass", "[message_queue]") {
  MessageQueue queue;
  queue.show(UiMessage::Liked);
  CHECK_FALSE(queue.tick(-10.0));
  CHECK_FALSE(queue.tick(std::numeric_limits<double>::quiet_NaN()));
  CHECK(queue.message() == UiMessage::Liked);
  CHECK(queue.heart());
  CHECK(queue.tick(2.3));
}

TEST_CASE("a newer message replaces one that offers no Undo", "[message_queue]") {
  MessageQueue queue;
  queue.status("Imported 3 visuals");
  queue.show(UiMessage::Unliked);
  CHECK(queue.message() == UiMessage::Unliked);
  CHECK(queue.text().empty());

  queue.status("Exported");
  CHECK(queue.message() == UiMessage::Custom);
  CHECK(queue.text() == "Exported");
}

TEST_CASE("only another Undo takes the place of an Undo", "[message_queue]") {
  MessageQueue queue;
  queue.show_undo(UiMessage::Hidden, "Hidden: A", {"a"});
  queue.show(UiMessage::Unliked);
  queue.show(UiMessage::FirstRunHint);
  CHECK(queue.message() == UiMessage::Hidden);
  CHECK(queue.text() == "Hidden: A");
  CHECK(queue.undo_ids() == std::vector<std::string>{"a"});

  queue.tick(5.0);
  queue.show_undo(UiMessage::Restored, "Restored 2 visuals", {"b", "c"});
  CHECK(queue.message() == UiMessage::Restored);
  CHECK(queue.text() == "Restored 2 visuals");
  CHECK(queue.undo_ids() == std::vector<std::string>{"b", "c"});
  CHECK_FALSE(queue.tick(5.9)); // With all of its own time.
  CHECK(queue.tick(0.2));
  CHECK(queue.undo_ids() == std::vector<std::string>{"b", "c"});
}

TEST_CASE("the newest status waits behind an Undo", "[message_queue]") {
  MessageQueue queue;
  queue.show_undo(UiMessage::Hidden, "Hidden: A", {"a"});
  queue.status("first");
  queue.status("second");
  queue.status("");
  queue.flush_status();
  CHECK(queue.message() == UiMessage::Hidden);
  CHECK(queue.serial() == 1); // Only the Undo has shown.

  SECTION("until its time is up") {
    CHECK(queue.tick(6.1));
  }
  SECTION("until it is cleared") {
    queue.clear();
  }
  CHECK(queue.message() == UiMessage::None);
  queue.flush_status();
  CHECK(queue.message() == UiMessage::Custom);
  CHECK(queue.text() == "second");
  CHECK(queue.serial() == 2);
  CHECK(queue.tick(4.1));
  queue.flush_status();
  CHECK(queue.message() == UiMessage::None); // It shows once.
}

TEST_CASE("a waiting status does not cut another message short", "[message_queue]") {
  MessageQueue queue;
  queue.show_undo(UiMessage::Hidden, "Hidden: A", {"a"});
  queue.status("waiting");
  queue.clear();
  queue.show(UiMessage::Liked);
  queue.flush_status();
  CHECK(queue.message() == UiMessage::Liked);
  queue.tick(2.3);
  queue.flush_status();
  CHECK(queue.text() == "waiting");
}

TEST_CASE("the serial counts each Undo and status, also a repeated one", "[message_queue]") {
  MessageQueue queue;
  queue.status("");
  queue.show(UiMessage::Liked);
  CHECK(queue.serial() == 0);
  queue.status("same");
  queue.status("same");
  CHECK(queue.serial() == 2);
  queue.show_undo(UiMessage::Hidden, "Hidden: A", {"a"});
  queue.show_undo(UiMessage::Hidden, "Hidden: A", {"a"});
  CHECK(queue.serial() == 4);
  queue.clear();
  CHECK(queue.serial() == 4);
}

TEST_CASE("Liked starts a short heart", "[message_queue]") {
  MessageQueue queue;
  CHECK_FALSE(queue.heart());
  queue.show(UiMessage::Unliked);
  CHECK_FALSE(queue.heart());
  queue.show(UiMessage::Liked);
  queue.tick(0.69);
  CHECK(queue.heart());
  queue.tick(0.02);
  CHECK_FALSE(queue.heart());
  CHECK(queue.message() == UiMessage::Liked);

  queue.show(UiMessage::Liked);
  queue.clear();
  CHECK_FALSE(queue.heart());
}

TEST_CASE("an Undo that ends leaves the heart of a late like", "[message_queue]") {
  MessageQueue queue;
  queue.show_undo(UiMessage::Hidden, "Hidden: A", {"a"});
  queue.tick(5.9);
  queue.show(UiMessage::Liked);
  CHECK(queue.message() == UiMessage::Hidden);
  CHECK(queue.heart());
  CHECK(queue.tick(0.2));
  CHECK(queue.heart());
}

TEST_CASE("a double press does not hide or restore two visuals", "[message_queue]") {
  MessageQueue queue;
  CHECK_FALSE(queue.blocks_press(UiAction::HideVisual));

  queue.show_undo(UiMessage::Hidden, "Hidden: A", {"a"});
  CHECK(queue.blocks_press(UiAction::HideVisual));
  CHECK_FALSE(queue.blocks_press(UiAction::RestoreVisual));
  CHECK_FALSE(queue.blocks_press(UiAction::Undo));
  queue.tick(0.39);
  CHECK(queue.blocks_press(UiAction::HideVisual));
  queue.tick(0.02);
  CHECK_FALSE(queue.blocks_press(UiAction::HideVisual));

  queue.show_undo(UiMessage::Restored, "Restored: A", {"a"});
  CHECK(queue.blocks_press(UiAction::RestoreVisual));
  CHECK_FALSE(queue.blocks_press(UiAction::HideVisual));
  queue.clear();
  CHECK_FALSE(queue.blocks_press(UiAction::RestoreVisual));
}

TEST_CASE("only a remote jumps to a new Undo", "[message_queue]") {
  UiState state;
  state.focused_id = "like";
  MessageQueue::focus_undo(state, InputMode::Pointer);
  MessageQueue::focus_undo(state, InputMode::Touch);
  CHECK(state.focused_id == "like");
  MessageQueue::focus_undo(state, InputMode::DPad);
  CHECK(state.focused_id == "undo");
}

TEST_CASE("the focus leaves an Undo that went away", "[message_queue]") {
  UiState state;
  state.screen = UiScreen::Settings;
  state.focused_id = "settings_vsync";
  CHECK_FALSE(MessageQueue::leave_undo(state));
  CHECK(state.focused_id == "settings_vsync");

  state.focused_id = "undo";
  state.screen = UiScreen::Controls;
  CHECK_FALSE(MessageQueue::leave_undo(state));
  CHECK(state.focused_id.empty());

  state.focused_id = "undo";
  state.screen = UiScreen::Settings;
  state.hidden_count = 1;
  CHECK(MessageQueue::leave_undo(state));
  CHECK(state.focused_id == "settings_restore_hidden");

  state.focused_id = "undo";
  state.hidden_count = 0;
  CHECK(MessageQueue::leave_undo(state));
  CHECK(state.focused_id == "settings_performance");
}
