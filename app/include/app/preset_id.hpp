#pragma once

#include <string_view>

namespace spectrae::app {

// The reserved prefix routes built-in visuals to the native renderer.
[[nodiscard]] inline bool is_native_preset_id(std::string_view id) {
  return id.starts_with("native:");
}

} // namespace spectrae::app
