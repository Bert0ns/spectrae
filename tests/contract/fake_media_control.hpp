#pragma once

#include "ports/i_media_control.hpp"

#include <optional>
#include <vector>

namespace spectrae::contract {

// Records the commands; the test decides what plays.
class FakeMediaControl final : public ports::IMediaControl {
public:
  void send(ports::MediaCommand command) override {
    sent.push_back(command);
  }
  [[nodiscard]] std::optional<bool> is_playing() override {
    ++reads;
    return playing;
  }

  std::vector<ports::MediaCommand> sent;
  std::optional<bool> playing = false;
  int reads = 0;
};

} // namespace spectrae::contract
