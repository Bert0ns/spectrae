#pragma once

#include <cstdint>
#include <optional>

namespace spectrae::ports {

enum class MediaCommand : std::uint8_t {
  Previous,
  PlayPause,
  Next,
};

// Remote control for the music of whatever app is playing. A host has one only on platforms where
// the commands can reach other apps.
class IMediaControl {
public:
  virtual ~IMediaControl() = default;

  // Fire and forget: without a player that listens, nothing happens.
  virtual void send(MediaCommand command) = 0;

  // Whether music is playing; empty if the platform cannot tell. May be a system call, so ask a
  // few times per second at most.
  [[nodiscard]] virtual std::optional<bool> is_playing() = 0;
};

} // namespace spectrae::ports
