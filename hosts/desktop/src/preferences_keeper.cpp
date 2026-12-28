#include "hosts/desktop/preferences_keeper.hpp"

#include "adapters/preset_manifest/combined_preset_repository.hpp"
#include "adapters/preset_manifest/preset_manifest_repository.hpp"

#include <chrono>
#include <exception>
#include <optional>
#include <string_view>
#include <system_error>
#include <utility>

namespace spectrae::hosts::desktop {

class PreferencesKeeper::Repository final : public ports::IPresetRepository {
public:
  Repository(PreferencesKeeper& keeper, std::unique_ptr<ports::IPresetRepository> inner)
      : keeper_(keeper), inner_(std::move(inner)) {}

  std::vector<core::PresetMetadata> list_presets() override {
    // Without waiting for a save: the file may lack what it writes and what comes after it.
    std::vector<core::PresetMetadata> presets = inner_->list_presets();
    for (core::PresetMetadata& preset : presets) {
      for (const Changes* changes : {&keeper_.in_flight_, &keeper_.unsaved_}) {
        if (const auto it = changes->find(preset.id); it != changes->end()) {
          preset.favorite = it->second.favorite;
          preset.banned = it->second.banned;
        }
      }
    }
    return presets;
  }
  std::optional<std::string> read_preset_text(std::string_view id) override {
    return inner_->read_preset_text(id);
  }
  bool save_preference(std::string_view id, bool favorite, bool banned) override {
    core::PresetMetadata preset;
    preset.id = id;
    preset.favorite = favorite;
    preset.banned = banned;
    return save_preferences({&preset, 1});
  }
  bool save_preferences(std::span<const core::PresetMetadata> presets) override {
    keeper_.save(presets);
    return true; // tick() reports a failure.
  }
  bool save_thumbnail(std::string_view id, std::string_view thumbnail) override {
    return inner_->save_thumbnail(id, thumbnail);
  }

private:
  PreferencesKeeper& keeper_;
  std::unique_ptr<ports::IPresetRepository> inner_;
};

PreferencesKeeper::PreferencesKeeper(std::filesystem::path path) : path_(std::move(path)) {}

PreferencesKeeper::~PreferencesKeeper() {
  flush();
}

std::unique_ptr<ports::IPresetRepository>
PreferencesKeeper::wrap(std::unique_ptr<ports::IPresetRepository> inner) {
  if (path_.empty()) {
    return inner;
  }
  return std::make_unique<Repository>(*this, std::move(inner));
}

void PreferencesKeeper::save(std::span<const core::PresetMetadata> presets) {
  if (path_.empty()) {
    return;
  }
  for (const core::PresetMetadata& preset : presets) {
    unsaved_.insert_or_assign(preset.id, preset);
    failed_ = false;
  }
}

bool PreferencesKeeper::write(const Changes& changes) {
  try {
    std::vector<core::PresetMetadata> presets;
    presets.reserve(changes.size());
    for (const auto& [id, preset] : changes) {
      presets.push_back(preset);
    }
    const std::lock_guard lock(file_mutex_);
    return adapters::preset_manifest::PresetManifestRepository({}, path_).save_preferences(presets);
  } catch (const std::exception&) {
    return false;
  }
}

bool PreferencesKeeper::collect() {
  if (saving_.get()) {
    in_flight_.clear();
    return true;
  }
  failed_ = unsaved_.empty();
  unsaved_.merge(in_flight_); // Keeps the newer state of a visual that changed meanwhile.
  in_flight_.clear();
  return false;
}

bool PreferencesKeeper::tick() {
  bool saved = true;
  if (saving_.valid()) {
    if (saving_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
      return true;
    }
    saved = collect();
  }
  if (unsaved_.empty() || failed_) {
    return saved;
  }
  in_flight_ = std::exchange(unsaved_, {});
  try {
    saving_ = std::async(std::launch::async, [this] { return write(in_flight_); });
  } catch (const std::system_error&) { // No thread available.
    unsaved_ = std::exchange(in_flight_, {});
    failed_ = true;
    return false;
  }
  return saved;
}

bool PreferencesKeeper::flush() {
  if (saving_.valid()) {
    collect();
  }
  if (!unsaved_.empty()) {
    failed_ = !write(unsaved_);
    if (failed_) {
      return false;
    }
    unsaved_.clear();
  }
  return true;
}

std::vector<core::PresetMetadata>
PreferencesKeeper::with_stored(std::vector<core::PresetMetadata> presets) {
  const std::lock_guard lock(file_mutex_);
  return adapters::preset_manifest::CombinedPresetRepository(nullptr, {}, path_, std::move(presets))
      .list_presets();
}

} // namespace spectrae::hosts::desktop
