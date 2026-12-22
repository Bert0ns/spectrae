#pragma once

#include <string_view>

namespace spectrae::hosts::desktop {

// "0.2.0" for a release, "0.2.0-dev (abc1234)" for a source build. The definition is generated, see
// cmake/BuildVersion.cmake.
[[nodiscard]] std::string_view build_version() noexcept;

} // namespace spectrae::hosts::desktop
