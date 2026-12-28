#pragma once

#include "shell/controller.hpp"
#include "ui/ui_state.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace spectrae::shell {

// The contents of a file of the app's licenses/ directory, or nullopt without that file.
using LicenseReader = std::function<std::optional<std::string>(std::string_view name)>;

// What About shows. Reads every text at once, so call it before the frame loop.
[[nodiscard]] std::shared_ptr<const ui::AppInfo> load_app_info(const LicenseReader& read);

// Handles HostRequest::OpenSourceCode and OpenPrivacyPolicy: opens the page with `open_url`, which
// returns whether it could, or else shows a message. Ignores every other request.
void open_about_page(Controller& controller, HostRequest request, bool (*open_url)(const char*));

} // namespace spectrae::shell
