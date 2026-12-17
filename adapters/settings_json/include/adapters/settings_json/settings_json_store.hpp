#pragma once

#include "core/user_settings.hpp"
#include "ports/i_settings_store.hpp"

#include <filesystem>

namespace spectrae::adapters::settings_json {

// Settings in one JSON object with "version": 1. Saving goes through a temp file and a rename, and
// keeps fields this build does not know (their numbers as doubles). A corrupt file is renamed to
// "<name>.bad". A file with a newer version, or one that cannot be read or moved aside, is neither
// used nor overwritten: load() returns the defaults and save() returns false.
class SettingsJsonStore final : public ports::ISettingsStore {
public:
  explicit SettingsJsonStore(std::filesystem::path path);

  [[nodiscard]] core::UserSettings load() override;
  bool save(const core::UserSettings& settings) override;

private:
  std::filesystem::path path_;
};

} // namespace spectrae::adapters::settings_json
