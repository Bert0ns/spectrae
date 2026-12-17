#include "hosts/desktop/settings_keeper.hpp"

#include <chrono>
#include <system_error>
#include <utility>

namespace spectrae::hosts::desktop {

SettingsKeeper::SettingsKeeper(std::unique_ptr<ports::ISettingsStore> store)
    : store_(std::move(store)) {
  if (store_) {
    settings_ = store_->load();
  }
}

SettingsKeeper::~SettingsKeeper() {
  flush();
}

void SettingsKeeper::update(core::UserSettings settings) {
  if (settings != settings_) {
    settings_ = std::move(settings);
    changed_ = store_ != nullptr;
  }
}

void SettingsKeeper::tick(double dt_seconds) {
  since_save_ += dt_seconds;
  if (saving_.valid()) {
    if (saving_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
      return;
    }
    failed_ = !saving_.get();
  }
  if (!changed_ || since_save_ < kMinSaveIntervalSeconds) {
    return;
  }
  changed_ = false;
  since_save_ = 0.0;
  try {
    saving_ = std::async(std::launch::async,
                         [store = store_.get(), copy = settings_] { return store->save(copy); });
  } catch (const std::system_error&) { // No thread available.
    failed_ = true;
  }
}

bool SettingsKeeper::flush() {
  if (saving_.valid()) {
    failed_ = !saving_.get();
  }
  if (changed_ || failed_) {
    failed_ = !store_->save(settings_);
    changed_ = false;
    since_save_ = 0.0;
  }
  return !failed_;
}

void apply_settings(app::Director& director, const core::UserSettings& settings) {
  director.set_auto_advance_seconds(settings.auto_advance_seconds);
  director.set_bass_reaction_percent(settings.bass_reaction_percent);
  director.set_pool(settings.pool);
  director.set_skip_flashing(settings.skip_flashing);
}

SpectrumStandIn::Switch SpectrumStandIn::update(app::Director* milkdrop, bool milkdrop_shown,
                                                const core::UserSettings& settings) {
  if (milkdrop == nullptr || (!milkdrop_shown && !standing_in_)) {
    standing_in_ = false; // Spectrum bars is the user's own choice, or all there is.
    return Switch::None;
  }
  milkdrop->set_skip_flashing(settings.skip_flashing);
  standing_in_ = milkdrop->emptied_by_user();
  if (standing_in_ == milkdrop_shown) {
    return standing_in_ ? Switch::ToSpectrum : Switch::ToMilkdrop;
  }
  return Switch::None;
}

} // namespace spectrae::hosts::desktop
