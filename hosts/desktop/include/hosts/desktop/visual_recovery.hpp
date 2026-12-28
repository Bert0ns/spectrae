#pragma once

#include "app/session.hpp"
#include "ports/i_visualizer_engine.hpp"

#include <string>

namespace spectrae::hosts::desktop {

// Ticks a session that plays MilkDrop presets next to Spectrum bars, and recovers when a visual
// fails to render: skips it for this session, then plays Spectrum bars if the next one fails too.
// Returns false when neither helped or no visual is left; the host then needs another engine.
// Selftests call Session::tick() instead, so that a failure ends the run. Render thread only.
[[nodiscard]] bool tick_with_recovery(app::Session& session, const ports::RenderTarget& target,
                                      double frame_cost_ms,
                                      void (*log_warning)(const std::string& text));

} // namespace spectrae::hosts::desktop
