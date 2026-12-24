#include "hosts/desktop/transfer_message.hpp"

#include "ui/words.hpp"

namespace spectrae::hosts::desktop {

namespace words = ui::words;
using adapters::preset_manifest::ExportFailure;

std::string import_message(const adapters::preset_manifest::ImportResult& result,
                           ui::Language language) {
  if (result.added == 0U && result.duplicates == 0U) {
    return result.failed > 0U ? words::kUnreadableFiles.in(language, result.failed)
                              : std::string(words::kNoneFound.in(language));
  }
  if (result.added == 0U && result.failed == 0U) {
    return std::string(words::kAllDuplicates.in(language));
  }
  std::string text;
  const auto add = [&](const ui::CountedPhrase& sentence, std::size_t count) {
    if (count > 0U) {
      text += (text.empty() ? "" : ". ") + sentence.in(language, count);
    }
  };
  add(words::kAdded, result.added);
  add(words::kDuplicates, result.duplicates);
  add(words::kUnreadable, result.failed);
  return text;
}

std::string export_message(const adapters::preset_manifest::ExportResult& result,
                           ui::Language language) {
  if (!result.ok) {
    switch (result.failure) {
    case ExportFailure::NothingLiked:
      return std::string(words::kNothingToExport.in(language));
    case ExportFailure::Unreadable:
      return std::string(words::kExportUnreadable.in(language));
    case ExportFailure::TooLarge:
      return std::string(words::kExportTooLarge.in(language));
    case ExportFailure::Other:
      break;
    }
    return std::string(words::kExportFailed.in(language));
  }
  std::string text = words::kExported.in(language, result.presets_exported);
  if (result.presets_skipped > 0U) {
    text += ". " + words::kSkipped.in(language, result.presets_skipped);
  }
  return text;
}

} // namespace spectrae::hosts::desktop
