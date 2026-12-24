#pragma once

#include "adapters/preset_manifest/preset_import_export.hpp"
#include "ui/language.hpp"

#include <string>

namespace spectrae::hosts::desktop {

// What the user reads after an import: "Added 12 visuals. 2 could not be read".
[[nodiscard]] std::string import_message(const adapters::preset_manifest::ImportResult& result,
                                         ui::Language language);

// What the user reads after an export. ExportResult::error is for logs and not part of it.
[[nodiscard]] std::string export_message(const adapters::preset_manifest::ExportResult& result,
                                         ui::Language language);

} // namespace spectrae::hosts::desktop
