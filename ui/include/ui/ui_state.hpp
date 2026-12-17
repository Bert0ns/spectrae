#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace spectrae::ui {

struct Viewport {
  std::string name;
  std::uint32_t width = 1280;
  std::uint32_t height = 720;
  float density_scale = 1.0F;
  bool is_tv = false;
  float text_scale = 1.0F; // The system's font size setting; see text_density().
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

// User intents a host maps its input events to.
enum class UiAction {
  ToggleOverlay,
  HideOverlay,
  ShowOverlay,
  ToggleFullscreen,
  NextPreset,
  PrevPreset,
  ToggleLock,
  ToggleFavorite,
  BanPreset,
  TogglePresetDrawer,
  SelectPreset,
  ToggleEngine,
  ToggleOverlayPin,
};

// Decides when the overlay is on screen. Starts hidden. Time only comes from `tick`, so it is
// deterministic.
class OverlayAutoHide {
public:
  static constexpr double kDefaultTimeoutSeconds = 3.0;

  // A negative or NaN timeout falls back to the default.
  explicit OverlayAutoHide(double timeout_seconds = kDefaultTimeoutSeconds);

  // Shows the overlay and restarts the inactivity timeout.
  void on_user_activity();
  // Explicitly hides the overlay and clears any active pin.
  void hide_now();
  // Hides (and unpins) when visible, or shows when hidden.
  void toggle();
  // Pinning reveals the overlay and keeps it visible across ticks; unpinning restarts the timeout.
  void set_pinned(bool pinned);
  void toggle_pinned();

  // Advances the inactivity time; negative or NaN `dt_seconds` counts as 0. A pinned overlay or an
  // open preset drawer keeps a visible overlay on screen and restarts the timeout, but never
  // reveals a hidden one.
  void tick(double dt_seconds, bool preset_drawer_open = false);

  [[nodiscard]] bool is_visible() const {
    return visible_;
  }
  [[nodiscard]] bool is_pinned() const {
    return pinned_;
  }
  [[nodiscard]] double timeout_seconds() const {
    return timeout_seconds_;
  }

private:
  double timeout_seconds_;
  double idle_seconds_ = 0.0;
  bool visible_ = false;
  bool pinned_ = false;
};

// The default is the pure visualization: full screen with no HUD.
struct UiState {
  bool overlay_visible = false;
  bool overlay_pinned = false;
  bool fullscreen = true; // Window mode for the host; layout does not depend on it.
  std::string preset_name;
  std::string preset_tier;
  bool is_favorite = false;
  bool is_locked = false;
  std::string audio_source_label;
  std::string audio_status_banner;
  // When non-empty, renders an engine-switch button (e.g. "MILKDROP" or "NATIVE") in the overlay.
  std::string engine_label;
  float fps = 60.0F;
  float internal_scale = 1.0F;
  bool preset_drawer_open = false;
  // Vertical scroll offset of the preset drawer list in viewport pixels (clamped to [0, max]).
  float drawer_scroll_offset = 0.0F;
  std::vector<std::string> drawer_presets;
  std::string focused_id;
};

[[nodiscard]] Viewport desktop_viewport();
[[nodiscard]] Viewport mobile_viewport();
[[nodiscard]] Viewport tv_viewport();
[[nodiscard]] std::array<Viewport, 3> default_viewports();
[[nodiscard]] InputMode default_input_mode(const Viewport& viewport);

} // namespace spectrae::ui
