#pragma once

#include "ui/ui_state.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace spectrae::hosts::desktop {

// Shown when the system opens no browser, as on some TVs. About has the address as text.
inline constexpr std::string_view kNoBrowserMessage = "Could not open a browser";

// The contents of a file of the app's licenses/ directory, or nullopt without that file.
using LicenseReader = std::function<std::optional<std::string>(std::string_view name)>;

// What About shows. Reads every text at once, so call it before the frame loop.
[[nodiscard]] std::shared_ptr<const ui::AppInfo> load_app_info(const LicenseReader& read);

} // namespace spectrae::hosts::desktop
