#pragma once

#include "core/preset_catalog.hpp"
#include "core/user_settings.hpp"
#include "ui/draw_list.hpp"
#include "ui/language.hpp"
#include "ui/long_text.hpp"
#include "ui/words.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace spectrae::ui {

// Parts of the viewport that display cutouts and system bars cover, in viewport pixels.
struct Insets {
  float left = 0.0F;
  float top = 0.0F;
  float right = 0.0F;
  float bottom = 0.0F;

  bool operator==(const Insets&) const = default;
};

// The insets of a safe rectangle given in window coordinates, `pixels_per_unit` viewport pixels
// each, as SDL_GetWindowSafeArea() reports it. No insets for a window or rectangle without area.
[[nodiscard]] Insets safe_area_insets(int window_w, int window_h, int x, int y, int w, int h,
                                      float pixels_per_unit) noexcept;

struct Viewport {
  std::string name;
  std::uint32_t width = 1280;
  std::uint32_t height = 720;
  float density_scale = 1.0F;
  bool is_tv = false;
  float text_scale = 1.0F; // The system's font size setting; see text_density().
  Insets insets{};
  bool reduced_motion = false; // The system asks for no animations.

  bool operator==(const Viewport&) const = default;
};

// Pixels per dp for text: the density times `text_scale`, held between 1.0 and 1.3. TV ignores the
// setting.
[[nodiscard]] float text_density(const Viewport& viewport) noexcept;

enum class InputMode {
  Pointer,
  Touch,
  DPad,
};

enum class DPadKey {
  Up,
  Down,
  Left,
  Right,
  Ok,
  Back,
};

// What is open on top of the visual. Exactly one at a time.
enum class UiScreen : std::uint8_t {
  None, // The bare visual.
  Controls,
  Library,
  Mood,
  Settings,
  FirstRun,
  NoSound,
  SoundSource,
  About,
  License, // One text listed in About, which it goes back to.
};
static_assert(static_cast<std::size_t>(UiScreen::License) + 1U == kUiScreenCount);

// A screen's panel, or kStill for the bare visual. Higher ones are drawn over lower ones while both
// are on their way, so the controls stay below every sheet, and Listening to over Settings.
[[nodiscard]] constexpr Surface panel_surface(UiScreen screen) {
  return static_cast<Surface>(screen);
}
// The message shown with a screen. Each screen has its own place for it.
[[nodiscard]] constexpr Surface message_surface(UiScreen screen) {
  return static_cast<Surface>(kUiScreenCount + static_cast<std::size_t>(screen));
}
// What still draws a surface that is gone: its commands as they were last.
using LeavingSurfaces = std::array<std::shared_ptr<const std::vector<DrawCmd>>, kSurfaceCount>;

// Everything except the bare visual and the controls. The controls are hidden while one is open.
[[nodiscard]] constexpr bool is_sheet(UiScreen screen) {
  return screen != UiScreen::None && screen != UiScreen::Controls;
}

// True where the library is a drawer: a bottom sheet that leaves the top of the visual in view.
// Side panels, the TV, and viewports too short to give height away have none.
[[nodiscard]] bool library_is_drawer(const Viewport& viewport);

// True if the screen is opaque and fills the viewport, so the host can skip the visual's frame.
[[nodiscard]] bool covers_visual(UiScreen screen, const Viewport& viewport);

// Filter chips in the library. They filter the grid without changing PlaybackPool.
enum class LibraryFilter : std::uint8_t {
  All,
  Liked,
  Calm,
  Flow,
  Wild,
  Hidden, // The only one that lists hidden visuals.
};

// User intents a host maps its input events to. Some take a value from UiActionArgs.
enum class UiAction : std::uint8_t {
  ToggleOverlay,
  HideOverlay,
  ShowOverlay,
  OpenScreen, // UiActionArgs::screen, and for UiScreen::License also license
  CloseScreen,
  ToggleFullscreen,
  NextPreset,
  PrevPreset,
  SelectPreset, // UiActionArgs::visual_id
  ToggleLock,
  ToggleFavorite,
  LikeOnly,   // Adds a like, never removes one.
  HideVisual, // Never show this preset again. Offers Undo.
  Undo,
  RestoreVisual, // One hidden visual: UiActionArgs::visual_id. Offers Undo.
  UnhideAll,     // Restores every hidden visual. Offers Undo.
  ImportVisuals,
  ExportLiked,
  SetPool,          // UiActionArgs::pool
  SetPace,          // UiActionArgs::seconds
  SetBassReaction,  // UiActionArgs::percent
  SetLibraryFilter, // UiActionArgs::filter
  ToggleSkipFlashing,
  ToggleKeepScreenClean,
  ToggleShowPerformance,
  ToggleVsync,
  SetFrameLimit,     // UiActionArgs::fps
  SelectAudioSource, // This device or an output device: UiActionArgs::output_device
  AcceptFirstRun,
  StartDemoBeat,
  AllowAudioAccess,
  UseMicrophone,
  DismissNoSound,
  PreviousSong,
  PlayPauseMusic,
  NextSong,
  OpenSourceCode,    // In the browser.
  OpenPrivacyPolicy, // In the browser.
};

struct UiActionArgs {
  UiScreen screen = UiScreen::Controls;
  std::string visual_id{};
  core::PlaybackPool pool = core::PlaybackPool::Everything;
  LibraryFilter filter = LibraryFilter::All;
  int seconds = 0;
  int percent = 100;
  int fps = 0; // One of core::kFrameLimits.
  std::string output_device{};
  std::size_t license = 0; // Index into AppInfo::licenses.
};

// The frame limit buttons of Settings, one for each of core::kFrameLimits and in its order.
struct FrameLimitChoice {
  int fps = 0;
  std::string_view id;
  Phrase label;
};
inline constexpr std::array<FrameLimitChoice, core::kFrameLimits.size()> kFrameLimitChoices{{
    {0, "frame_limit_none", words::kNoLimit},
    {180, "frame_limit_180", words::kFps180},
    {120, "frame_limit_120", words::kFps120},
    {60, "frame_limit_60", words::kFps60},
    {30, "frame_limit_30", words::kFps30},
}};

struct AudioDeviceOption {
  std::string id;
  std::string label;

  bool operator==(const AudioDeviceOption&) const = default;
};

// Short feedback above the controls, one at a time.
enum class UiMessage : std::uint8_t {
  None,
  Liked,
  Unliked,
  Hidden,   // Comes with Undo. Uses UiState::custom_message, which names the visual.
  Restored, // One visual or all. Comes with Undo. Uses UiState::custom_message.
  LikedPoolEmpty,
  MoodPoolEmpty,
  FirstRunHint,
  Custom, // Uses UiState::custom_message.
};

// Messages with an Undo button.
[[nodiscard]] constexpr bool offers_undo(UiMessage message) {
  return message == UiMessage::Hidden || message == UiMessage::Restored;
}

// The fixed words of a message; empty for those that use UiState::custom_message.
[[nodiscard]] std::string_view message_text(UiMessage message, InputMode mode, Language language);
[[nodiscard]] double message_seconds(UiMessage message);

// Time left as the countdown shows it: whole seconds, or whole minutes above 90 s, rounded up.
// `countdown_seconds` returns the same number for as long as the text stays the same. The unit
// symbols are the same in every language.
[[nodiscard]] int countdown_seconds(double seconds_left);
[[nodiscard]] std::string countdown_text(int seconds);

// Counts the time without input while the controls are shown. Time only comes from `tick`, so it
// is deterministic.
class OverlayAutoHide {
public:
  static constexpr double kTimeoutSeconds = 5.0;
  static constexpr double kTvTimeoutSeconds = 8.0;

  void set_timeout(double seconds) {
    timeout_seconds_ = seconds;
  }
  // Any input.
  void restart() {
    idle_seconds_ = 0.0;
  }
  // Returns true once the controls should hide. A negative or NaN `dt_seconds` counts as 0, and so
  // does all time while `paused`.
  bool tick(double dt_seconds, bool paused);

  [[nodiscard]] double timeout_seconds() const {
    return timeout_seconds_;
  }

private:
  double timeout_seconds_ = kTimeoutSeconds;
  double idle_seconds_ = 0.0;
};

// One entry of the library.
struct VisualItem {
  std::string id;
  std::string title;
  std::string author{};
  core::Mood mood = core::Mood::Flow;
  bool liked = false;
  bool flashing = false;
  bool hidden = false;     // Listed under LibraryFilter::Hidden and nowhere else.
  std::string thumbnail{}; // Image key, empty if there is none.

  bool operator==(const VisualItem&) const = default;
};

struct LibraryCounts {
  std::size_t all = 0; // Without the hidden ones, like the liked and the moods.
  std::size_t liked = 0;
  std::size_t calm = 0;
  std::size_t flow = 0;
  std::size_t wild = 0;
  std::size_t hidden = 0;

  // How many visuals were counted.
  [[nodiscard]] std::size_t total() const noexcept {
    return all + hidden;
  }
  [[nodiscard]] std::size_t count_for(LibraryFilter filter) const noexcept;
};

struct LibraryFilterCache {
  LibraryCounts counts{};
  LibraryFilter filter = LibraryFilter::All;
  // Indices into UiState::visuals matching `filter`.
  std::vector<std::size_t> filtered_indices{};
};

[[nodiscard]] bool matches_library_filter(const VisualItem& item, LibraryFilter filter) noexcept;
[[nodiscard]] LibraryCounts count_library_visuals(std::span<const VisualItem> visuals) noexcept;
[[nodiscard]] std::shared_ptr<const LibraryFilterCache>
build_library_cache(std::span<const VisualItem> visuals, LibraryFilter filter,
                    std::optional<LibraryCounts> known_counts = std::nullopt);
[[nodiscard]] std::optional<std::size_t>
find_filtered_visual_index(std::span<const VisualItem> visuals, LibraryFilter filter,
                           std::size_t filtered_index) noexcept;
[[nodiscard]] std::optional<std::size_t>
find_filtered_position(std::span<const VisualItem> visuals, LibraryFilter filter,
                       std::string_view visual_id) noexcept;
[[nodiscard]] std::string_view library_filter_label(LibraryFilter filter,
                                                    Language language) noexcept;
[[nodiscard]] std::string_view pool_label(core::PlaybackPool pool, Language language) noexcept;
[[nodiscard]] std::string library_chip_id(LibraryFilter filter);
[[nodiscard]] std::optional<LibraryFilter> library_filter_for_chip(std::string_view id) noexcept;
// The chip that lists what `pool` plays: Everything is All, the others their own chip.
[[nodiscard]] LibraryFilter library_filter_for_pool(core::PlaybackPool pool) noexcept;
[[nodiscard]] std::string library_card_id(std::size_t filtered_index);
[[nodiscard]] std::optional<std::size_t> library_card_index(std::string_view id) noexcept;

// The rows of the TV library, in the order they are shown. Liked is left out while nothing is
// liked, and a mood without visuals has no row.
enum class TvRow : std::uint8_t {
  Liked,
  Calm,
  Flow,
  Wild,
};
inline constexpr std::size_t kTvRowCount = 4;

[[nodiscard]] std::string_view tv_row_label(TvRow row, Language language) noexcept;
// Whether `item` is listed in `row`. A liked visual is in Liked and in its mood's row, a hidden one
// in none.
[[nodiscard]] bool tv_row_has(TvRow row, const VisualItem& item) noexcept;
// A card of the TV library: `column` counts from the left of its row.
[[nodiscard]] std::string tv_card_id(TvRow row, std::size_t column);
struct TvCardRef {
  TvRow row = TvRow::Calm;
  std::size_t column = 0;

  bool operator==(const TvCardRef&) const = default;
};
[[nodiscard]] std::optional<TvCardRef> tv_card_ref(std::string_view id) noexcept;

// The visuals of each TV row as indices into `visuals`, in the order the rows are shown. Rows
// without visuals are left out. The Liked filter leaves only Liked; the other filters are ignored.
struct TvRowItems {
  TvRow row = TvRow::Calm;
  std::vector<std::size_t> items;
};
[[nodiscard]] std::vector<TvRowItems> tv_rows(std::span<const VisualItem> visuals,
                                              LibraryFilter filter);
// The first card that lists `visual_id`; the first card of all if none does. Empty without rows.
[[nodiscard]] std::optional<TvCardRef> tv_first_card(std::span<const VisualItem> visuals,
                                                     const std::vector<TvRowItems>& rows,
                                                     std::string_view visual_id) noexcept;
// The visual a card shows, as an index into the visuals `rows` were made from.
[[nodiscard]] std::optional<std::size_t> tv_card_visual(const std::vector<TvRowItems>& rows,
                                                        TvCardRef card) noexcept;

inline constexpr std::string_view kSourceUrl = "https://github.com/Bert0ns/spectrae";
// The page in site/privacy/. Store listings and released apps point to it: never move it.
inline constexpr std::string_view kPrivacyPolicyUrl = "https://bert0ns.github.io/spectrae/privacy/";

// What the build and its files say about the app. The host loads it once, at the start.
struct AppInfo {
  struct License {
    Phrase title; // For the row in About and the title of the text.
    Phrase about;
    std::shared_ptr<const LongText> text{}; // Null when this copy of the app has no such file.
  };
  std::string version{}; // "0.2.0", or "0.2.0-dev (abc1234)" for a build between releases.
  std::vector<License> licenses{};
};

// "about_license_<index>", the row of a license in About, and the index back from it.
[[nodiscard]] std::string license_row_id(std::size_t index);
[[nodiscard]] std::optional<std::size_t> license_row_index(std::string_view id) noexcept;

// What the UI shows, as data: layouts turn it into text. The default is the pure visualization,
// full screen with nothing on top.
struct UiState {
  Language language = Language::English; // The system's. Widget ids do not depend on it.
  UiScreen screen = UiScreen::None;
  bool fullscreen = true; // Window mode for the host; layout does not depend on it.

  // The visual that is playing.
  std::string visual_id{};
  std::string title{};
  std::string author{};
  bool liked = false;
  bool locked = false;
  bool can_hide = true; // False without a visual, and for a hidden one that plays as a last resort.

  core::PlaybackPool pool = core::PlaybackPool::Everything;
  int interval_seconds = 20;
  // From countdown_seconds(). Empty while nothing changes by itself.
  std::optional<int> seconds_left{};
  // 0 to 1 over the interval. Moves every frame, so it never counts as a change of the layout.
  float ring_progress = 0.0F;

  std::vector<VisualItem> visuals{}; // Filled while the library is open.
  // Optional cache populated by controllers so layout_library() stays O(visible rows) for every
  // filter. Leave null when constructing UiState directly to fall back to scanning `visuals`.
  std::shared_ptr<const LibraryFilterCache> library_cache{};
  // Thumbnail keys for Calm, Flow, and Wild while What plays next is open.
  std::array<std::string, 3> mood_thumbnails{};
  std::size_t hidden_count = 0;
  std::size_t liked_count = 0;
  std::size_t exportable_count = 0; // The liked visuals with a file.
  bool skip_flashing = false;
  bool keep_screen_clean = false;
  int bass_reaction_percent = 100;
  // Whether v-sync is on, as the host found it. Empty for a host that has no choice.
  std::optional<bool> vsync{};
  bool vsync_refused = false; // The driver keeps `vsync` as it is, against the setting.
  int frame_limit_fps = 0;    // One of core::kFrameLimits.
  // Set by the host when it can listen through a microphone. Device audio and the demo beat work
  // on every host.
  bool microphone_supported = false;
  bool demo_mode = false;
  std::string output_device{};
  std::vector<AudioDeviceOption> audio_output_devices{};
  LibraryFilter library_filter = LibraryFilter::All;

  // Set when the host can control the music of other apps; without it there are no music controls.
  bool music_controls = false;
  std::optional<bool> music_playing{}; // Empty if the host cannot tell.

  UiMessage message = UiMessage::None;
  std::string custom_message{}; // Shown for UiMessage::Custom, Hidden, and Restored.
  bool heart = false;           // The large heart after a like.

  float fps = 60.0F;
  float internal_scale = 1.0F;

  // The performance readout, a setting. It names the sound source from `audio_source_label`.
  bool show_performance = false;
  // Android reports missing RECORD_AUDIO; switches the No sound yet sheet to Allow access.
  bool audio_permission_missing = false;

  // The host's words for the capture in use and for a fallback. The label is what `Listening to`
  // marks and names, and what the readout shows.
  std::string audio_source_label{};
  std::string audio_status_banner{};

  // Scroll offsets of the library grid (vertical) and chip strip (horizontal) in viewport pixels,
  // clamped to [0, max].
  float library_scroll_offset = 0.0F;
  float library_chip_scroll_offset = 0.0F;
  // Scroll offset of the settings panel (vertical) in viewport pixels, clamped to [0, max].
  float settings_scroll_offset = 0.0F;
  // The same for the Listening to list, so that Settings keeps its own place meanwhile.
  float sound_source_scroll_offset = 0.0F;
  float about_scroll_offset = 0.0F;
  float license_scroll_offset = 0.0F;
  std::shared_ptr<const AppInfo> app_info{};
  std::size_t license = 0; // The one UiScreen::License shows.
  std::string focused_id{};
  // Draws the focus outside InputMode::DPad too, once a keyboard moves it.
  bool focus_visible = false;

  // The TV library: the column each row last had the focus in, and how far each row is scrolled
  // to the left, in viewport pixels. Indexed by TvRow. The layout clamps both.
  std::array<std::size_t, kTvRowCount> tv_row_columns{};
  std::array<float, kTvRowCount> tv_row_scroll{};

  // The one-time TV hint with a drawing of the remote's keys, over the bare visual.
  bool start_hint = false;

  // The button under the pointer, and whether it has been there long enough for its tooltip.
  std::string hovered_id{};
  bool tooltip = false;

  // How far each surface has come in. Like `ring_progress`, renderers read it when they draw, so it
  // never counts as a change of the layout.
  Reveals reveals = all_revealed();
  // Pictures of what is on its way out. No widget belongs to them, so nothing on them reacts.
  LeavingSurfaces leaving{};

  [[nodiscard]] bool overlay_visible() const {
    return screen != UiScreen::None;
  }
  [[nodiscard]] bool has_leaving() const {
    return std::any_of(leaving.begin(), leaving.end(),
                       [](const auto& commands) { return commands != nullptr; });
  }
  // True if there is anything to draw: a message can outlive the controls.
  [[nodiscard]] bool has_content() const {
    return overlay_visible() || message != UiMessage::None || heart || has_leaving() ||
           show_performance || start_hint;
  }
};

// The words of the message on screen.
[[nodiscard]] std::string_view message_text(const UiState& state, InputMode mode);

[[nodiscard]] Viewport desktop_viewport();
[[nodiscard]] Viewport mobile_viewport();
[[nodiscard]] Viewport tv_viewport();
[[nodiscard]] Viewport narrow_phone_viewport();
[[nodiscard]] Viewport large_text_phone_viewport();
[[nodiscard]] Viewport landscape_phone_viewport();
[[nodiscard]] Viewport foldable_viewport();
// Every screen shape the gallery covers.
[[nodiscard]] std::vector<Viewport> default_viewports();
[[nodiscard]] InputMode default_input_mode(const Viewport& viewport);

} // namespace spectrae::ui
