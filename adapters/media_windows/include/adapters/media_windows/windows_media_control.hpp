#pragma once

#include "ports/i_media_control.hpp"

#include <cstdint>

namespace spectrae::adapters::media_windows {

// The virtual key code of a command (VK_MEDIA_*).
[[nodiscard]] std::uint16_t media_virtual_key(ports::MediaCommand command) noexcept;

// Presses the media keys of the keyboard, which Windows hands to the app that plays.
class WindowsMediaControl final : public ports::IMediaControl {
public:
  void send(ports::MediaCommand command) override;
  // Always empty: the keys give no answer.
  [[nodiscard]] std::optional<bool> is_playing() override {
    return std::nullopt;
  }
};

} // namespace spectrae::adapters::media_windows
