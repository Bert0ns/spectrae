#include "shell/playback_projection.hpp"

#include <algorithm>
#include <cctype>
#include <optional>
#include <string_view>

namespace spectrae::shell {
namespace {

std::string_view preferred_mood_preset(core::Mood mood) {
  switch (mood) {
  case core::Mood::Calm:
    return "Mashup (13)";
  case core::Mood::Flow:
    return "Fractical dancer";
  case core::Mood::Wild:
    return "maggot filigree";
  }
  return "";
}

bool contains_ci(std::string_view haystack, std::string_view needle) {
  if (needle.empty()) {
    return false;
  }
  return std::search(haystack.begin(), haystack.end(), needle.begin(), needle.end(),
                     [](char a, char b) {
                       return std::tolower(static_cast<unsigned char>(a)) ==
                              std::tolower(static_cast<unsigned char>(b));
                     }) != haystack.end();
}

std::string mood_thumbnail_for(const app::Director& source, core::Mood mood) {
  const std::string_view preferred = preferred_mood_preset(mood);
  const bool skip_flashing = source.skip_flashing();
  std::string fallback;
  for (const core::PresetMetadata* preset :
       source.catalog().eligible_for_tier(core::PresetTier::DesktopOnly)) {
    if (core::mood_of(*preset) != mood) {
      continue;
    }
    if (skip_flashing && core::is_flashing(*preset)) {
      continue;
    }
    if (preset->thumbnail.empty()) {
      continue;
    }
    if (contains_ci(preset->name, preferred)) {
      return preset->thumbnail;
    }
    if (fallback.empty()) {
      fallback = preset->thumbnail;
    }
  }
  return fallback;
}

} // namespace

const std::string& title_of(const core::PresetMetadata& preset) {
  return preset.name.empty() ? preset.id : preset.name;
}

void filter_library(ui::UiState& state) {
  const std::optional<ui::LibraryCounts> known_counts =
      state.library_cache != nullptr ? std::optional(state.library_cache->counts) : std::nullopt;
  state.library_cache = ui::build_library_cache(state.visuals, state.library_filter, known_counts);
}

void PlaybackProjection::project_playback(ui::UiState& state, const app::Session* session,
                                          const core::UserSettings& settings) {
  const core::PresetMetadata* current = nullptr;
  state.locked = false;
  state.seconds_left.reset();
  state.ring_progress = 0.0F;
  if (session != nullptr) {
    const app::Director& director = session->director();
    current = director.current_preset();
    state.locked = director.is_locked();
    if (const std::optional<double> left = director.seconds_until_next()) {
      state.seconds_left = ui::countdown_seconds(*left);
      state.ring_progress = static_cast<float>(1.0 - *left / director.auto_advance_seconds());
    }
  }
  if (current != nullptr) {
    state.visual_id = current->id;
    state.title = title_of(*current);
    state.author = current->author;
    state.liked = current->favorite;
  } else {
    state.visual_id.clear();
    state.title.clear();
    state.author.clear();
    state.liked = false;
  }
  state.can_hide = current != nullptr && !current->banned;
  if (session != nullptr) {
    const app::UserLibrary& library = session->library();
    state.pool = session->director().pool();
    state.hidden_count = library.hidden_count();
    state.liked_count = library.liked_count();
    state.exportable_count = library.exportable_count();
    if (state.screen == ui::UiScreen::Mood) {
      state.mood_thumbnails = {
          mood_thumbnail_for(session->director(), core::Mood::Calm),
          mood_thumbnail_for(session->director(), core::Mood::Flow),
          mood_thumbnail_for(session->director(), core::Mood::Wild),
      };
    }
  } else {
    state.pool = settings.pool;
    state.hidden_count = 0;
    state.liked_count = 0;
    state.exportable_count = 0;
    state.mood_thumbnails = {};
  }
  state.interval_seconds = settings.auto_advance_seconds;
}

bool PlaybackProjection::project_library(ui::UiState& state, const core::PresetCatalog& catalog) {
  if (catalog_ == &catalog && catalog_revision_ == catalog.revision()) {
    return false;
  }
  catalog_ = &catalog;
  catalog_revision_ = catalog.revision();
  state.visuals.clear();
  for (const core::PresetMetadata& preset : catalog.presets()) {
    // Every hidden one, as UserLibrary::hidden_count() counts them and Restore all restores them.
    if (!preset.banned && !core::is_eligible(preset, core::PresetTier::DesktopOnly)) {
      continue;
    }
    state.visuals.push_back({.id = preset.id,
                             .title = title_of(preset),
                             .author = preset.author,
                             .mood = core::mood_of(preset),
                             .liked = preset.favorite,
                             .flashing = core::is_flashing(preset),
                             .hidden = preset.banned,
                             .thumbnail = preset.thumbnail});
  }
  ++visuals_revision_;
  state.library_cache.reset(); // Its counts were of the old list.
  filter_library(state);
  return true;
}

void PlaybackProjection::forget_visuals(ui::UiState& state) {
  if (!state.visuals.empty() || state.library_cache != nullptr) {
    ++visuals_revision_;
  }
  state.visuals.clear();
  state.library_cache.reset();
  state.mood_thumbnails = {};
  catalog_ = nullptr;
}

} // namespace spectrae::shell
