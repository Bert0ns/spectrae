#include "ui/ui_state.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <span>
#include <system_error>
#include <utility>

namespace spectrae::ui {

float text_density(const Viewport& viewport) noexcept {
  constexpr float kMaxTextScale = 1.3F;
  const bool larger = !viewport.is_tv && viewport.text_scale > 1.0F; // False for NaN.
  return viewport.density_scale * (larger ? std::min(viewport.text_scale, kMaxTextScale) : 1.0F);
}

namespace {

// Narrower viewports use the dock layout, whose settings fill the screen.
constexpr float kWideDockMinWidthDp = 600.0F;
// Shorter ones keep the full-screen library: a quarter of them would show little of the visual.
constexpr float kDrawerMinHeightDp = 480.0F;
constexpr int kMaxCountdownSeconds = 90;

// Whether the width inside the insets is that of the dock layout.
bool narrow(const Viewport& viewport) {
  const float density = viewport.density_scale > 0.0F ? viewport.density_scale : 1.0F;
  const float width =
      static_cast<float>(viewport.width) - viewport.insets.left - viewport.insets.right;
  return width / density < kWideDockMinWidthDp;
}

// The number that makes up the rest of `id` after `prefix`.
std::optional<std::size_t> index_after(std::string_view id, std::string_view prefix) noexcept {
  if (!id.starts_with(prefix) || id.size() == prefix.size()) {
    return std::nullopt;
  }
  std::size_t index = 0;
  const char* const end = id.data() + id.size();
  const auto [ptr, ec] = std::from_chars(id.data() + prefix.size(), end, index);
  if (ec != std::errc{} || ptr != end) {
    return std::nullopt;
  }
  return index;
}

} // namespace

bool library_is_drawer(const Viewport& viewport) {
  const float density = viewport.density_scale > 0.0F ? viewport.density_scale : 1.0F;
  const float height =
      static_cast<float>(viewport.height) - viewport.insets.top - viewport.insets.bottom;
  return !viewport.is_tv && narrow(viewport) && height / density >= kDrawerMinHeightDp;
}

bool covers_visual(UiScreen screen, const Viewport& viewport) {
  if (screen == UiScreen::FirstRun) {
    return true;
  }
  if (viewport.is_tv) {
    return screen == UiScreen::Library;
  }
  if (screen == UiScreen::Library) {
    return narrow(viewport) && !library_is_drawer(viewport);
  }
  return (screen == UiScreen::Settings || screen == UiScreen::About ||
          screen == UiScreen::License) &&
         narrow(viewport);
}

Insets safe_area_insets(int window_w, int window_h, int x, int y, int w, int h,
                        float pixels_per_unit) noexcept {
  if (window_w <= 0 || window_h <= 0 || w <= 0 || h <= 0 || !(pixels_per_unit > 0.0F)) {
    return {};
  }
  const auto inset = [pixels_per_unit](int units) {
    return static_cast<float>(std::max(units, 0)) * pixels_per_unit;
  };
  return {inset(x), inset(y), inset(window_w - x - w), inset(window_h - y - h)};
}

std::string_view message_text(UiMessage message, InputMode mode, Language language) {
  switch (message) {
  case UiMessage::None:
    return {};
  case UiMessage::Liked:
    return words::kLikedMessage.in(language);
  case UiMessage::Unliked:
    return words::kUnlikedMessage.in(language);
  case UiMessage::LikedPoolEmpty:
    return words::kLikeFirst.in(language);
  case UiMessage::MoodPoolEmpty:
    return words::kMoodEmpty.in(language);
  case UiMessage::FirstRunHint:
    return (mode == InputMode::Pointer ? words::kHintPointer : words::kHintTouch).in(language);
  case UiMessage::Hidden:
  case UiMessage::Restored:
  case UiMessage::Custom:
    return {};
  }
  return {};
}

std::string_view message_text(const UiState& state, InputMode mode) {
  return state.message == UiMessage::Custom || offers_undo(state.message)
             ? std::string_view(state.custom_message)
             : message_text(state.message, mode, state.language);
}

double message_seconds(UiMessage message) {
  switch (message) {
  case UiMessage::None:
    return 0.0;
  case UiMessage::Hidden:
  case UiMessage::Restored:
    return 6.0;
  case UiMessage::Custom:
    return 4.0;
  default:
    return 2.2;
  }
}

int countdown_seconds(double seconds_left) {
  const int seconds = static_cast<int>(std::ceil(seconds_left));
  return seconds > kMaxCountdownSeconds ? (seconds + 59) / 60 * 60 : seconds;
}

std::string countdown_text(int seconds) {
  return seconds > kMaxCountdownSeconds ? std::to_string(seconds / 60) + " min"
                                        : std::to_string(seconds) + " s";
}

bool OverlayAutoHide::tick(double dt_seconds, bool paused) {
  if (!paused && dt_seconds > 0.0) { // False for NaN.
    idle_seconds_ += dt_seconds;
  }
  return !paused && idle_seconds_ >= timeout_seconds_;
}

std::size_t LibraryCounts::count_for(LibraryFilter filter) const noexcept {
  switch (filter) {
  case LibraryFilter::All:
    return all;
  case LibraryFilter::Liked:
    return liked;
  case LibraryFilter::Calm:
    return calm;
  case LibraryFilter::Flow:
    return flow;
  case LibraryFilter::Wild:
    return wild;
  case LibraryFilter::Hidden:
    return hidden;
  }
  return all;
}

bool matches_library_filter(const VisualItem& item, LibraryFilter filter) noexcept {
  if (item.hidden != (filter == LibraryFilter::Hidden)) {
    return false;
  }
  switch (filter) {
  case LibraryFilter::All:
  case LibraryFilter::Hidden:
    return true;
  case LibraryFilter::Liked:
    return item.liked;
  case LibraryFilter::Calm:
    return item.mood == core::Mood::Calm;
  case LibraryFilter::Flow:
    return item.mood == core::Mood::Flow;
  case LibraryFilter::Wild:
    return item.mood == core::Mood::Wild;
  }
  return false;
}

LibraryCounts count_library_visuals(std::span<const VisualItem> visuals) noexcept {
  LibraryCounts counts;
  for (const VisualItem& item : visuals) {
    if (item.hidden) {
      ++counts.hidden;
      continue;
    }
    ++counts.all;
    if (item.liked) {
      ++counts.liked;
    }
    switch (item.mood) {
    case core::Mood::Calm:
      ++counts.calm;
      break;
    case core::Mood::Flow:
      ++counts.flow;
      break;
    case core::Mood::Wild:
      ++counts.wild;
      break;
    }
  }
  return counts;
}

std::shared_ptr<const LibraryFilterCache>
build_library_cache(std::span<const VisualItem> visuals, LibraryFilter filter,
                    std::optional<LibraryCounts> known_counts) {
  auto cache = std::make_shared<LibraryFilterCache>();
  cache->filter = filter;
  cache->counts = known_counts.has_value() && known_counts->total() == visuals.size()
                      ? *known_counts
                      : count_library_visuals(visuals);
  cache->filtered_indices.reserve(cache->counts.count_for(filter));
  for (std::size_t i = 0; i < visuals.size(); ++i) {
    if (matches_library_filter(visuals[i], filter)) {
      cache->filtered_indices.push_back(i);
    }
  }
  return cache;
}

std::optional<std::size_t> find_filtered_visual_index(std::span<const VisualItem> visuals,
                                                      LibraryFilter filter,
                                                      std::size_t filtered_index) noexcept {
  std::size_t match = 0;
  for (std::size_t i = 0; i < visuals.size(); ++i) {
    if (matches_library_filter(visuals[i], filter)) {
      if (match == filtered_index) {
        return i;
      }
      ++match;
    }
  }
  return std::nullopt;
}

std::optional<std::size_t> find_filtered_position(std::span<const VisualItem> visuals,
                                                  LibraryFilter filter,
                                                  std::string_view visual_id) noexcept {
  if (visual_id.empty()) {
    return std::nullopt;
  }
  std::size_t match = 0;
  for (const VisualItem& item : visuals) {
    if (!matches_library_filter(item, filter)) {
      continue;
    }
    if (item.id == visual_id) {
      return match;
    }
    ++match;
  }
  return std::nullopt;
}

std::string_view library_filter_label(LibraryFilter filter, Language language) noexcept {
  switch (filter) {
  case LibraryFilter::All:
    return words::kAll.in(language);
  case LibraryFilter::Liked:
    return words::kLiked.in(language);
  case LibraryFilter::Calm:
    return words::kCalm.in(language);
  case LibraryFilter::Flow:
    return words::kFlow.in(language);
  case LibraryFilter::Wild:
    return words::kWild.in(language);
  case LibraryFilter::Hidden:
    return words::kHidden.in(language);
  }
  return words::kAll.in(language);
}

std::string_view pool_label(core::PlaybackPool pool, Language language) noexcept {
  return pool == core::PlaybackPool::Everything
             ? words::kEverything.in(language)
             : library_filter_label(library_filter_for_pool(pool), language);
}

std::string library_chip_id(LibraryFilter filter) {
  switch (filter) {
  case LibraryFilter::All:
    return "library_chip_all";
  case LibraryFilter::Liked:
    return "library_chip_liked";
  case LibraryFilter::Calm:
    return "library_chip_calm";
  case LibraryFilter::Flow:
    return "library_chip_flow";
  case LibraryFilter::Wild:
    return "library_chip_wild";
  case LibraryFilter::Hidden:
    return "library_chip_hidden";
  }
  return "library_chip_all";
}

std::optional<LibraryFilter> library_filter_for_chip(std::string_view id) noexcept {
  if (id == "library_chip_all") {
    return LibraryFilter::All;
  }
  if (id == "library_chip_liked") {
    return LibraryFilter::Liked;
  }
  if (id == "library_chip_calm") {
    return LibraryFilter::Calm;
  }
  if (id == "library_chip_flow") {
    return LibraryFilter::Flow;
  }
  if (id == "library_chip_wild") {
    return LibraryFilter::Wild;
  }
  if (id == "library_chip_hidden") {
    return LibraryFilter::Hidden;
  }
  return std::nullopt;
}

LibraryFilter library_filter_for_pool(core::PlaybackPool pool) noexcept {
  switch (pool) {
  case core::PlaybackPool::Everything:
    return LibraryFilter::All;
  case core::PlaybackPool::Liked:
    return LibraryFilter::Liked;
  case core::PlaybackPool::Calm:
    return LibraryFilter::Calm;
  case core::PlaybackPool::Flow:
    return LibraryFilter::Flow;
  case core::PlaybackPool::Wild:
    return LibraryFilter::Wild;
  }
  return LibraryFilter::All;
}

std::string library_card_id(std::size_t filtered_index) {
  return "library_card_" + std::to_string(filtered_index);
}

std::optional<std::size_t> library_card_index(std::string_view id) noexcept {
  return index_after(id, "library_card_");
}

std::string license_row_id(std::size_t index) {
  return "about_license_" + std::to_string(index);
}

std::optional<std::size_t> license_row_index(std::string_view id) noexcept {
  return index_after(id, "about_license_");
}

std::string_view tv_row_label(TvRow row, Language language) noexcept {
  switch (row) {
  case TvRow::Liked:
    return words::kLiked.in(language);
  case TvRow::Calm:
    return words::kCalm.in(language);
  case TvRow::Flow:
    return words::kFlow.in(language);
  case TvRow::Wild:
    return words::kWild.in(language);
  }
  return {};
}

bool tv_row_has(TvRow row, const VisualItem& item) noexcept {
  if (item.hidden) {
    return false;
  }
  switch (row) {
  case TvRow::Liked:
    return item.liked;
  case TvRow::Calm:
    return item.mood == core::Mood::Calm;
  case TvRow::Flow:
    return item.mood == core::Mood::Flow;
  case TvRow::Wild:
    return item.mood == core::Mood::Wild;
  }
  return false;
}

std::string tv_card_id(TvRow row, std::size_t column) {
  return "tv_card_" + std::to_string(static_cast<unsigned>(row)) + "_" + std::to_string(column);
}

std::optional<TvCardRef> tv_card_ref(std::string_view id) noexcept {
  constexpr std::string_view kPrefix = "tv_card_";
  if (!id.starts_with(kPrefix)) {
    return std::nullopt;
  }
  const std::string_view rest = id.substr(kPrefix.size());
  const std::size_t split = rest.find('_');
  if (split == std::string_view::npos || split == 0U) {
    return std::nullopt;
  }
  unsigned row = 0;
  std::size_t column = 0;
  const std::string_view row_text = rest.substr(0, split);
  const std::string_view column_text = rest.substr(split + 1U);
  const auto [row_end, row_ec] =
      std::from_chars(row_text.data(), row_text.data() + row_text.size(), row);
  const auto [col_end, col_ec] =
      std::from_chars(column_text.data(), column_text.data() + column_text.size(), column);
  if (row_ec != std::errc{} || row_end != row_text.data() + row_text.size() ||
      col_ec != std::errc{} || col_end != column_text.data() + column_text.size() ||
      row >= kTvRowCount || column_text.empty()) {
    return std::nullopt;
  }
  return TvCardRef{static_cast<TvRow>(row), column};
}

std::vector<TvRowItems> tv_rows(std::span<const VisualItem> visuals, LibraryFilter filter) {
  std::vector<TvRowItems> rows;
  for (std::size_t r = 0; r < kTvRowCount; ++r) {
    const auto row = static_cast<TvRow>(r);
    if (filter == LibraryFilter::Liked && row != TvRow::Liked) {
      continue;
    }
    TvRowItems found{.row = row, .items = {}};
    for (std::size_t i = 0; i < visuals.size(); ++i) {
      if (tv_row_has(row, visuals[i])) {
        found.items.push_back(i);
      }
    }
    if (!found.items.empty()) {
      rows.push_back(std::move(found));
    }
  }
  return rows;
}

std::optional<TvCardRef> tv_first_card(std::span<const VisualItem> visuals,
                                       const std::vector<TvRowItems>& rows,
                                       std::string_view visual_id) noexcept {
  if (rows.empty()) {
    return std::nullopt;
  }
  if (!visual_id.empty()) {
    for (const TvRowItems& row : rows) {
      for (std::size_t column = 0; column < row.items.size(); ++column) {
        if (visuals[row.items[column]].id == visual_id) {
          return TvCardRef{row.row, column};
        }
      }
    }
  }
  return TvCardRef{rows.front().row, 0};
}

std::optional<std::size_t> tv_card_visual(const std::vector<TvRowItems>& rows,
                                          TvCardRef card) noexcept {
  for (const TvRowItems& row : rows) {
    if (row.row == card.row) {
      return card.column < row.items.size() ? std::optional(row.items[card.column]) : std::nullopt;
    }
  }
  return std::nullopt;
}

Viewport desktop_viewport() {
  return Viewport{
      .name = "desktop",
      .width = 1280,
      .height = 720,
      .density_scale = 1.0F,
      .is_tv = false,
  };
}

Viewport mobile_viewport() {
  return Viewport{
      .name = "mobile",
      .width = 1080,
      .height = 2400,
      .density_scale = 3.0F,
      .is_tv = false,
  };
}

Viewport tv_viewport() {
  return Viewport{
      .name = "tv",
      .width = 1920,
      .height = 1080,
      .density_scale = 1.5F,
      .is_tv = true,
  };
}

Viewport narrow_phone_viewport() {
  return Viewport{.name = "phone_narrow", .width = 960, .height = 2100, .density_scale = 3.0F};
}

Viewport large_text_phone_viewport() {
  Viewport viewport = mobile_viewport();
  viewport.name = "phone_large_text";
  viewport.text_scale = 1.3F;
  return viewport;
}

Viewport landscape_phone_viewport() {
  return Viewport{.name = "phone_landscape", .width = 2340, .height = 1080, .density_scale = 2.75F};
}

Viewport foldable_viewport() {
  return Viewport{.name = "foldable", .width = 1968, .height = 2184, .density_scale = 2.625F};
}

std::vector<Viewport> default_viewports() {
  return {desktop_viewport(),      mobile_viewport(),           tv_viewport(),
          narrow_phone_viewport(), large_text_phone_viewport(), landscape_phone_viewport(),
          foldable_viewport()};
}

InputMode default_input_mode(const Viewport& viewport) {
  if (viewport.is_tv) {
    return InputMode::DPad;
  }
  const std::string_view name = viewport.name;
  if (name == "mobile" || name.starts_with("phone") || viewport.width < viewport.height) {
    return InputMode::Touch;
  }
  return InputMode::Pointer;
}

} // namespace spectrae::ui
