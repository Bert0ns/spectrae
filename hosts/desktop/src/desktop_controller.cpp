#include "hosts/desktop/desktop_controller.hpp"

#include "core/preset_catalog.hpp"
#include "ui/layout.hpp"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace spectrae::hosts::desktop {
namespace {

using ui::UiAction;

// Fields that change the overlay's pixels. `focused_id` is left out: the pointer UI never sets it.
bool same_overlay_content(const ui::UiState& a, const ui::UiState& b) {
  return a.overlay_visible == b.overlay_visible && a.preset_name == b.preset_name &&
         a.preset_tier == b.preset_tier && a.is_favorite == b.is_favorite &&
         a.is_locked == b.is_locked && a.audio_source_label == b.audio_source_label &&
         a.audio_status_banner == b.audio_status_banner && a.fps == b.fps &&
         a.internal_scale == b.internal_scale && a.preset_drawer_open == b.preset_drawer_open &&
         a.drawer_presets == b.drawer_presets;
}

bool contains(const ui::Rect& rect, float x, float y) {
  return x >= rect.x && y >= rect.y && x < rect.x + rect.w && y < rect.y + rect.h;
}

std::optional<UiAction> action_for_widget(std::string_view id) {
  if (id == "prev") {
    return UiAction::PrevPreset;
  }
  if (id == "next") {
    return UiAction::NextPreset;
  }
  if (id == "play_pause_lock") {
    return UiAction::ToggleLock;
  }
  if (id == "favorite") {
    return UiAction::ToggleFavorite;
  }
  if (id == "ban") {
    return UiAction::BanPreset;
  }
  if (id == "presets_drawer") {
    return UiAction::TogglePresetDrawer;
  }
  if (id.starts_with("drawer_item_")) {
    return UiAction::SelectPreset;
  }
  return std::nullopt;
}

} // namespace

KeyBinding binding_for(Key key) {
  const auto ui_action = [](UiAction action) { return KeyBinding{KeyBinding::Kind::Ui, action}; };
  switch (key) {
  case Key::F:
  case Key::F11:
    return ui_action(UiAction::ToggleFullscreen);
  case Key::H:
    return ui_action(UiAction::ToggleOverlay);
  case Key::Space:
  case Key::Tab:
    return ui_action(UiAction::ShowOverlay);
  case Key::Right:
  case Key::N:
    return ui_action(UiAction::NextPreset);
  case Key::Left:
  case Key::P:
    return ui_action(UiAction::PrevPreset);
  case Key::L:
    return ui_action(UiAction::ToggleLock);
  case Key::V:
    return ui_action(UiAction::ToggleFavorite);
  case Key::B:
    return ui_action(UiAction::BanPreset);
  case Key::D:
    return ui_action(UiAction::TogglePresetDrawer);
  case Key::E:
    return KeyBinding{KeyBinding::Kind::ToggleEngine, UiAction::ToggleOverlay};
  case Key::Escape:
    return KeyBinding{KeyBinding::Kind::Escape, UiAction::HideOverlay};
  case Key::Q:
    return KeyBinding{KeyBinding::Kind::Quit, UiAction::HideOverlay};
  }
  return ui_action(UiAction::ShowOverlay);
}

std::string_view tier_label(const core::PresetMetadata& preset) {
  switch (preset.tier) {
  case core::PresetTier::TvSafe:
    return "TV-SAFE";
  case core::PresetTier::DesktopOnly:
    return "DESKTOP";
  case core::PresetTier::Blocked:
    return "BLOCKED";
  }
  return "";
}

DesktopController::DesktopController(bool fullscreen, double overlay_timeout_seconds)
    : auto_hide_(overlay_timeout_seconds) {
  state_.fullscreen = fullscreen;
  sync();
}

void DesktopController::bind_director(app::Director* director) {
  director_ = director;
  sync();
}

HostRequest DesktopController::handle_key(Key key) {
  const KeyBinding binding = binding_for(key);
  switch (binding.kind) {
  case KeyBinding::Kind::Ui:
    return dispatch(binding.action);
  case KeyBinding::Kind::Quit:
    return HostRequest::Quit;
  case KeyBinding::Kind::ToggleEngine:
    return HostRequest::ToggleEngine;
  case KeyBinding::Kind::Escape:
    if (state_.preset_drawer_open) {
      state_.preset_drawer_open = false;
      auto_hide_.on_user_activity();
      sync();
      return HostRequest::None;
    }
    if (auto_hide_.is_visible()) {
      return dispatch(UiAction::HideOverlay);
    }
    return HostRequest::Quit;
  }
  return HostRequest::None;
}

HostRequest DesktopController::handle_pointer_click(float x, float y) {
  if (!auto_hide_.is_visible()) {
    return dispatch(UiAction::ShowOverlay);
  }
  const ui::LayoutResult layout = ui::compute_layout(state_, viewport_, ui::InputMode::Pointer);
  // Later widgets draw on top, so search from the back.
  for (auto it = layout.widgets.rbegin(); it != layout.widgets.rend(); ++it) {
    if (!it->visible || !contains(it->rect, x, y)) {
      continue;
    }
    if (const std::optional<UiAction> action = action_for_widget(it->id)) {
      return dispatch(*action);
    }
    // A panel or label: keep the overlay up.
    return dispatch(UiAction::ShowOverlay);
  }
  return dispatch(UiAction::HideOverlay);
}

void DesktopController::handle_pointer_motion() {
  if (auto_hide_.is_visible()) {
    auto_hide_.on_user_activity();
  }
}

HostRequest DesktopController::dispatch(UiAction action) {
  HostRequest request = HostRequest::None;
  bool keep_alive = true;
  switch (action) {
  case UiAction::ToggleOverlay:
    auto_hide_.toggle();
    keep_alive = false;
    break;
  case UiAction::HideOverlay:
    auto_hide_.hide_now();
    keep_alive = false;
    break;
  case UiAction::ShowOverlay:
    auto_hide_.on_user_activity();
    break;
  case UiAction::ToggleFullscreen:
    state_.fullscreen = !state_.fullscreen;
    request = HostRequest::ApplyFullscreen;
    break;
  case UiAction::NextPreset:
    if (director_ != nullptr) {
      director_->next_preset();
    }
    break;
  case UiAction::PrevPreset:
    if (director_ != nullptr) {
      director_->previous_preset();
    }
    break;
  case UiAction::ToggleLock:
    if (director_ != nullptr) {
      director_->toggle_lock();
    }
    break;
  case UiAction::ToggleFavorite:
    if (director_ != nullptr) {
      director_->toggle_favorite();
    }
    break;
  case UiAction::BanPreset:
    if (director_ != nullptr) {
      director_->ban_current();
    }
    break;
  case UiAction::TogglePresetDrawer:
    state_.preset_drawer_open = !state_.preset_drawer_open;
    if (state_.preset_drawer_open) {
      auto_hide_.on_user_activity();
    }
    break;
  case UiAction::SelectPreset:
    // Director has no jump-to-preset yet; selecting a drawer row only keeps the overlay up.
    break;
  }
  // Acting on a visible overlay restarts its timeout; preset keys never reveal a hidden one.
  if (keep_alive && auto_hide_.is_visible()) {
    auto_hide_.on_user_activity();
  }
  if (!auto_hide_.is_visible()) {
    state_.preset_drawer_open = false;
  }
  sync();
  return request;
}

void DesktopController::tick(double dt_seconds) {
  auto_hide_.tick(dt_seconds, state_.preset_drawer_open);
  if (!auto_hide_.is_visible()) {
    state_.preset_drawer_open = false;
  }
  sync();
}

void DesktopController::set_viewport(const ui::Viewport& viewport) {
  viewport_ = viewport;
}

void DesktopController::set_fullscreen(bool fullscreen) {
  state_.fullscreen = fullscreen;
}

void DesktopController::set_audio_label(std::string label) {
  state_.audio_source_label = std::move(label);
  sync();
}

void DesktopController::set_audio_banner(std::string banner) {
  state_.audio_status_banner = std::move(banner);
  sync();
}

void DesktopController::set_frame_stats(float fps, float internal_scale) {
  state_.fps = fps;
  state_.internal_scale = internal_scale;
  sync();
}

void DesktopController::sync() {
  state_.overlay_visible = auto_hide_.is_visible();

  state_.preset_name.clear();
  state_.preset_tier.clear();
  state_.is_favorite = false;
  state_.is_locked = false;
  state_.drawer_presets.clear();
  if (director_ != nullptr) {
    state_.is_locked = director_->is_locked();
    const core::PresetMetadata* current = director_->current_preset();
    if (current != nullptr) {
      state_.preset_name = current->name.empty() ? current->id : current->name;
      state_.preset_tier = std::string(tier_label(*current));
      state_.is_favorite = current->favorite;
    }
    // A window of the playable presets starting at the current one, so it is always listed.
    const std::vector<const core::PresetMetadata*> eligible =
        director_->catalog().eligible_for_tier(core::PresetTier::DesktopOnly);
    std::size_t start = 0;
    if (current != nullptr) {
      const auto it = std::find(eligible.begin(), eligible.end(), current);
      if (it != eligible.end()) {
        start = static_cast<std::size_t>(it - eligible.begin());
      }
    }
    const std::size_t count = std::min(kDrawerPresetCount, eligible.size());
    for (std::size_t i = 0; i < count; ++i) {
      const core::PresetMetadata* preset = eligible[(start + i) % eligible.size()];
      state_.drawer_presets.push_back(preset->name.empty() ? preset->id : preset->name);
    }
  }

  if (!same_overlay_content(last_synced_, state_)) {
    ++revision_;
    last_synced_ = state_;
  }
}

} // namespace spectrae::hosts::desktop
