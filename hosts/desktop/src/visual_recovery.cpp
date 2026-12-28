#include "hosts/desktop/visual_recovery.hpp"

#include "hosts/desktop/host_support.hpp"

#include <exception>

namespace spectrae::hosts::desktop {

bool tick_with_recovery(app::Session& session, const ports::RenderTarget& target,
                        double frame_cost_ms, void (*log_warning)(const std::string& text)) {
  app::Director& director = session.director();
  const auto warn = [&](const std::exception& error) {
    const core::PresetMetadata* preset = director.current_preset();
    log_warning("render failed (preset=" + (preset != nullptr ? preset->id : "-") +
                "): " + error.what());
  };
  try {
    session.tick(target, frame_cost_ms);
    return director.current_preset() != nullptr;
  } catch (const std::exception& error) {
    warn(error);
  }
  try {
    if (!director.skip_broken_current()) {
      return false;
    }
    session.tick(target);
    return true;
  } catch (const std::exception& error) {
    warn(error);
  }
  try {
    if (!director.select_preset(kSpectrumBarsId)) {
      return false;
    }
    session.tick(target);
    return true;
  } catch (const std::exception& error) {
    warn(error);
  }
  return false;
}

} // namespace spectrae::hosts::desktop
