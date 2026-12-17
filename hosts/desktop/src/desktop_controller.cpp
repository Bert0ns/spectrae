#include "hosts/desktop/desktop_controller.hpp"

#include "core/preset_catalog.hpp"
#include "ui/layout.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <optional>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace spectrae::hosts::desktop {
namespace {

using ui::UiAction;

// Fields that change the overlay's pixels. `focused_id` is left out: the pointer UI never sets it.
bool same_overlay_content(const ui::UiState& a, const ui::UiState& b) {
  return a.overlay_visible == b.overlay_visible && a.overlay_pinned == b.overlay_pinned &&
         a.preset_name == b.preset_name && a.preset_tier == b.preset_tier &&
         a.is_favorite == b.is_favorite && a.is_locked == b.is_locked &&
         a.audio_source_label == b.audio_source_label &&
         a.audio_status_banner == b.audio_status_banner && a.engine_label == b.engine_label &&
         a.fps == b.fps && a.internal_scale == b.internal_scale &&
         a.preset_drawer_open == b.preset_drawer_open &&
         (!a.preset_drawer_open || (a.drawer_presets == b.drawer_presets &&
                                    a.drawer_scroll_offset == b.drawer_scroll_offset));
}

bool contains(const ui::Rect& rect, float x, float y) {
  return x >= rect.x && y >= rect.y && x < rect.x + rect.w && y < rect.y + rect.h;
}

bool drawer_matches_catalog(const core::PresetCatalog& catalog,
                            const std::vector<std::string>& drawer_ids) {
  std::size_t idx = 0;
  for (const core::PresetMetadata& preset : catalog.presets()) {
    if (!core::is_eligible(preset, core::PresetTier::DesktopOnly)) {
      continue;
    }
    if (idx >= drawer_ids.size() || drawer_ids[idx] != preset.id) {
      return false;
    }
    ++idx;
  }
  return idx == drawer_ids.size();
}

bool hit_widget(const ui::WidgetBox& widget, float x, float y) {
  if (!widget.visible || !contains(widget.rect, x, y)) {
    return false;
  }
  if (widget.clip_rect.has_value() && !contains(*widget.clip_rect, x, y)) {
    return false;
  }
  return true;
}

std::optional<std::size_t> drawer_item_index(std::string_view id) {
  constexpr std::string_view kPrefix = "drawer_item_";
  if (!id.starts_with(kPrefix)) {
    return std::nullopt;
  }
  const std::string_view suffix = id.substr(kPrefix.size());
  if (suffix.empty()) {
    return std::nullopt;
  }
  std::size_t index = 0;
  const char* end = suffix.data() + suffix.size();
  const auto [ptr, ec] = std::from_chars(suffix.data(), end, index);
  if (ec != std::errc{} || ptr != end) {
    return std::nullopt;
  }
  return index;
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
  if (id == "engine_toggle") {
    return UiAction::ToggleEngine;
  }
  if (id == "pin_overlay") {
    return UiAction::ToggleOverlayPin;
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
  case Key::I:
    return ui_action(UiAction::ToggleOverlayPin);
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
  drawer_dirty_ = true;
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
      state_.drawer_scroll_offset = 0.0F;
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
  const ui::LayoutResult layout = ui::compute_layout(state_, viewport_, input_mode_);
  // Later widgets draw on top, so search from the back.
  for (auto it = layout.widgets.rbegin(); it != layout.widgets.rend(); ++it) {
    if (!hit_widget(*it, x, y)) {
      continue;
    }
    if (const std::optional<std::size_t> index = drawer_item_index(it->id)) {
      if (director_ != nullptr && *index < drawer_preset_ids_.size()) {
        const std::string target_id = drawer_preset_ids_[*index];
        director_->select_preset(target_id);
      }
      return dispatch(UiAction::SelectPreset);
    }
    if (const std::optional<UiAction> action = action_for_widget(it->id)) {
      return dispatch(*action);
    }
    // A panel or label: keep the overlay up.
    return dispatch(UiAction::ShowOverlay);
  }
  if (auto_hide_.is_pinned()) {
    return dispatch(UiAction::ShowOverlay);
  }
  return dispatch(UiAction::HideOverlay);
}

void DesktopController::handle_pointer_motion() {
  if (auto_hide_.is_visible()) {
    auto_hide_.on_user_activity();
  }
}

void DesktopController::scroll_drawer(float delta_y) {
  if (!state_.overlay_visible || !state_.preset_drawer_open || !std::isfinite(delta_y)) {
    return;
  }
  const ui::LayoutResult layout = ui::compute_layout(state_, viewport_, input_mode_);
  state_.drawer_scroll_offset = std::clamp(layout.drawer_scroll.scroll_offset + delta_y, 0.0F,
                                           layout.drawer_scroll.max_scroll);
  auto_hide_.on_user_activity();
  sync();
}

bool DesktopController::is_point_in_drawer(float x, float y) const {
  if (!state_.overlay_visible || !state_.preset_drawer_open) {
    return false;
  }
  const ui::LayoutResult layout = ui::compute_layout(state_, viewport_, input_mode_);
  return layout.drawer_scroll.open && contains(layout.drawer_scroll.drawer_rect, x, y);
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
      drawer_dirty_ = true;
    }
    break;
  case UiAction::TogglePresetDrawer:
    state_.preset_drawer_open = !state_.preset_drawer_open;
    state_.drawer_scroll_offset = 0.0F;
    if (state_.preset_drawer_open) {
      drawer_dirty_ = true;
      auto_hide_.on_user_activity();
    }
    break;
  case UiAction::SelectPreset:
    // Drawer selection invokes Director::select_preset() before dispatching this action to keep
    // the overlay alive and re-sync projected state.
    break;
  case UiAction::ToggleEngine:
    request = HostRequest::ToggleEngine;
    break;
  case UiAction::ToggleOverlayPin:
    auto_hide_.toggle_pinned();
    keep_alive = false;
    break;
  }
  // Acting on a visible overlay restarts its timeout; preset keys never reveal a hidden one.
  if (keep_alive && auto_hide_.is_visible()) {
    auto_hide_.on_user_activity();
  }
  if (!auto_hide_.is_visible()) {
    state_.preset_drawer_open = false;
    state_.drawer_scroll_offset = 0.0F;
  }
  sync();
  return request;
}

void DesktopController::tick(double dt_seconds) {
  auto_hide_.tick(dt_seconds, state_.preset_drawer_open);
  if (!auto_hide_.is_visible()) {
    state_.preset_drawer_open = false;
    state_.drawer_scroll_offset = 0.0F;
  }
  sync();
}

void DesktopController::set_viewport(const ui::Viewport& viewport) {
  const bool changed = viewport.width != viewport_.width || viewport.height != viewport_.height ||
                       viewport.density_scale != viewport_.density_scale ||
                       viewport.text_scale != viewport_.text_scale ||
                       viewport.is_tv != viewport_.is_tv;
  viewport_ = viewport;
  if (changed && state_.overlay_visible && state_.preset_drawer_open &&
      state_.drawer_scroll_offset > 0.0F) {
    const ui::LayoutResult layout = ui::compute_layout(state_, viewport_, input_mode_);
    state_.drawer_scroll_offset = layout.drawer_scroll.scroll_offset;
    sync();
  }
}

void DesktopController::set_input_mode(ui::InputMode mode) {
  if (mode != input_mode_) {
    input_mode_ = mode;
    ++revision_;
  }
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

void DesktopController::set_engine_label(std::string label) {
  state_.engine_label = std::move(label);
  sync();
}

void DesktopController::set_frame_stats(float fps, float internal_scale) {
  // Kept at the precision the HUD prints ("60 FPS | 0.75x"), so jitter below it never bumps the
  // revision and re-rasterizes an overlay that would look the same.
  state_.fps = std::round(fps);
  state_.internal_scale = std::round(internal_scale * 100.0F) / 100.0F;
  sync();
}

void DesktopController::refresh_drawer() {
  state_.drawer_presets.clear();
  drawer_preset_ids_.clear();
  if (director_ == nullptr) {
    state_.drawer_scroll_offset = 0.0F;
    return;
  }
  // All playable presets in stable catalog order so switching presets never reorders rows or
  // resets the user's scroll position.
  const std::vector<const core::PresetMetadata*> eligible =
      director_->catalog().eligible_for_tier(core::PresetTier::DesktopOnly);
  state_.drawer_presets.reserve(eligible.size());
  drawer_preset_ids_.reserve(eligible.size());
  for (const core::PresetMetadata* preset : eligible) {
    state_.drawer_presets.push_back(preset->name.empty() ? preset->id : preset->name);
    drawer_preset_ids_.push_back(preset->id);
  }
  if (state_.drawer_scroll_offset > 0.0F) {
    const ui::LayoutResult layout = ui::compute_layout(state_, viewport_, input_mode_);
    state_.drawer_scroll_offset = layout.drawer_scroll.scroll_offset;
  }
}

void DesktopController::sync() {
  state_.overlay_visible = auto_hide_.is_visible();
  state_.overlay_pinned = auto_hide_.is_pinned();
  if (!state_.overlay_visible) {
    state_.preset_drawer_open = false;
    state_.drawer_scroll_offset = 0.0F;
    if (last_synced_.overlay_visible) {
      ++revision_;
      last_synced_.overlay_visible = false;
      last_synced_.overlay_pinned = false;
      last_synced_.preset_drawer_open = false;
      last_synced_.drawer_scroll_offset = 0.0F;
    }
    return;
  }

  if (director_ == nullptr) {
    state_.preset_name.clear();
    state_.preset_tier.clear();
    state_.is_favorite = false;
    state_.is_locked = false;
    if (state_.preset_drawer_open &&
        (drawer_dirty_ || !state_.drawer_presets.empty() || !drawer_preset_ids_.empty())) {
      state_.drawer_presets.clear();
      drawer_preset_ids_.clear();
      state_.drawer_scroll_offset = 0.0F;
      drawer_director_ = nullptr;
      drawer_dirty_ = false;
    }
  } else {
    state_.is_locked = director_->is_locked();
    const core::PresetMetadata* current = director_->current_preset();
    if (current != nullptr) {
      const std::string_view name =
          current->name.empty() ? std::string_view(current->id) : std::string_view(current->name);
      if (state_.preset_name != name) {
        state_.preset_name.assign(name);
      }
      const std::string_view tier = tier_label(*current);
      if (state_.preset_tier != tier) {
        state_.preset_tier.assign(tier);
      }
      state_.is_favorite = current->favorite;
    } else {
      state_.preset_name.clear();
      state_.preset_tier.clear();
      state_.is_favorite = false;
    }

    if (state_.preset_drawer_open) {
      if (drawer_dirty_ || drawer_director_ != director_ ||
          !drawer_matches_catalog(director_->catalog(), drawer_preset_ids_)) {
        if (drawer_director_ != director_) {
          state_.drawer_scroll_offset = 0.0F;
        }
        refresh_drawer();
        drawer_director_ = director_;
        drawer_dirty_ = false;
      }
    }
  }

  if (!same_overlay_content(last_synced_, state_)) {
    ++revision_;
    last_synced_ = state_;
  }
}

} // namespace spectrae::hosts::desktop
