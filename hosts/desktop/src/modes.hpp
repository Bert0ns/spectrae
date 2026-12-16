#pragma once

#include "hosts/desktop/desktop_cli.hpp"

namespace spectrae::hosts::desktop {

// Headless: renders --frames scripted frames, writes the JSON report, returns the exit code.
int run_selftest(const DesktopCliOptions& options);

// The interactive SDL3 window. Returns the process exit code.
int run_window(const DesktopCliOptions& options);

} // namespace spectrae::hosts::desktop
