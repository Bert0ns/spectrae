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
};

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

struct UiState {
  bool overlay_visible = true;
  std::string preset_name;
  std::string preset_tier;
  bool is_favorite = false;
  bool is_locked = false;
  std::string audio_source_label;
  std::string audio_status_banner;
  float fps = 60.0F;
  float internal_scale = 1.0F;
  bool preset_drawer_open = false;
  std::vector<std::string> drawer_presets;
  std::string focused_id;
};

[[nodiscard]] Viewport desktop_viewport();
[[nodiscard]] Viewport mobile_viewport();
[[nodiscard]] Viewport tv_viewport();
[[nodiscard]] std::array<Viewport, 3> default_viewports();
[[nodiscard]] InputMode default_input_mode(const Viewport& viewport);

} // namespace spectrae::ui
