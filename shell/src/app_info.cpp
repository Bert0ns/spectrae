#include "shell/app_info.hpp"

#include "shell/build_version.hpp"

#include <utility>

namespace spectrae::shell {

std::shared_ptr<const ui::AppInfo> load_app_info(const LicenseReader& read) {
  const auto text = [](const std::optional<std::string>& file) {
    return file && !file->empty() ? std::make_shared<const ui::LongText>(*file) : nullptr;
  };
  std::optional<std::string> agpl = read("AGPL-3.0.txt");
  if (!agpl) {
    agpl = read("LICENSE"); // Its name in the desktop archives.
  }
  ui::AppInfo info{.version = std::string(build_version())};
  info.licenses = {
      {.title = ui::words::kAgpl, .about = ui::words::kAgplAbout, .text = text(agpl)},
      {.title = ui::words::kLgpl,
       .about = ui::words::kLgplAbout,
       .text = text(read("LGPL-2.1.txt"))},
      {.title = ui::words::kNotices,
       .about = ui::words::kNoticesAbout,
       .text = text(read("NOTICE.txt"))},
  };
  return std::make_shared<const ui::AppInfo>(std::move(info));
}

void open_about_page(Controller& controller, HostRequest request, bool (*open_url)(const char*)) {
  std::string_view url;
  if (request == HostRequest::OpenSourceCode) {
    url = ui::kSourceUrl;
  } else if (request == HostRequest::OpenPrivacyPolicy) {
    url = ui::kPrivacyPolicyUrl;
  } else {
    return;
  }
  if (!open_url(url.data())) {
    controller.show_status_message(ui::words::kNoBrowser);
  }
}

} // namespace spectrae::shell
