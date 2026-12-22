#include "hosts/desktop/app_info.hpp"

#include "hosts/desktop/build_version.hpp"

#include <utility>

namespace spectrae::hosts::desktop {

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
      {.title = "GNU AGPL 3.0", .about = "The license of Spectrae", .text = text(agpl)},
      {.title = "GNU LGPL 2.1",
       .about = "The license of libprojectM",
       .text = text(read("LGPL-2.1.txt"))},
      {.title = "Notices",
       .about = "Libraries, fonts, and visuals by others",
       .text = text(read("NOTICE.txt"))},
  };
  return std::make_shared<const ui::AppInfo>(std::move(info));
}

} // namespace spectrae::hosts::desktop
