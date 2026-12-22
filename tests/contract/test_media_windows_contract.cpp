#include "adapters/media_windows/windows_media_control.hpp"

#include <catch2/catch_test_macros.hpp>

// send() is not called: it would press real keys on the machine that runs the tests.
TEST_CASE("Windows media keys have the documented codes and claim no state", "[contract][media]") {
  using spectrae::adapters::media_windows::media_virtual_key;
  using spectrae::ports::MediaCommand;
  CHECK(media_virtual_key(MediaCommand::Next) == 0xB0);
  CHECK(media_virtual_key(MediaCommand::Previous) == 0xB1);
  CHECK(media_virtual_key(MediaCommand::PlayPause) == 0xB3);

  spectrae::adapters::media_windows::WindowsMediaControl control;
  CHECK_FALSE(control.is_playing().has_value());
}
