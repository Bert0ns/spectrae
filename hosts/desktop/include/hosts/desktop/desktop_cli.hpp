#pragma once

#include "core/user_settings.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace spectrae::hosts::desktop {

enum class EngineChoice : std::uint8_t {
  Auto,     // projectM when built, otherwise the native engine.
  Native,   // NativeShaderEngine.
  ProjectM, // ProjectMEngine (needs SPECTRAE_ENABLE_PROJECTM).
  None,     // No GL engine: a frozen test pattern behind the overlay (software presentation).
};

struct DesktopCliOptions {
  bool show_help = false;
  bool selftest = false;
  std::uint32_t frames = 120;
  // True when --frames was given. The window then quits after that many frames.
  bool frames_given = false;
  std::uint32_t width = 640;
  std::uint32_t height = 360;
  // True when --width / --height was given. Without them the window opens at 1280x720.
  bool width_given = false;
  bool height_given = false;
  // Empty picks the mode default: live capture (PulseAudio on Linux, WASAPI loopback on Windows)
  // for the window, synthetic for --selftest. Otherwise "live" ("pulse" is an alias),
  // "synthetic", or a WAV file path.
  std::string audio;
  EngineChoice engine = EngineChoice::Auto;
  // True when --engine was given. It then wins over the stored style for this run.
  bool engine_given = false;
  std::optional<std::filesystem::path> manifest;
  // Favorite and ban flags; defaults to preferences.json next to the manifest.
  std::optional<std::filesystem::path> prefs;
  // Directory the manifest's preset paths are relative to; defaults to the manifest's directory.
  std::optional<std::filesystem::path> presets_dir;
  std::filesystem::path out = "out/desktop_selftest.json";
  // True when --out was given. A GL window then records telemetry and writes it there on exit.
  bool out_given = false;
  // --selftest only: a PNG of the frame where the library is open (frame N/2).
  std::optional<std::filesystem::path> screenshot;
  // One or more .milk files or .zip archives to import on startup (for headless/CLI testing).
  std::vector<std::filesystem::path> import_paths;
  bool fullscreen = true;
};

struct CliParseResult {
  std::optional<DesktopCliOptions> options;
  std::string error; // Set when options is empty.
};

inline constexpr std::uint32_t kMaxFrames = 1'000'000;
inline constexpr std::uint32_t kMinDimension = 16;
inline constexpr std::uint32_t kMaxDimension = 16384;
inline constexpr std::uint32_t kDefaultWindowWidth = 1280;
inline constexpr std::uint32_t kDefaultWindowHeight = 720;

[[nodiscard]] inline std::uint32_t effective_window_width(const DesktopCliOptions& options) {
  return options.width_given ? options.width : kDefaultWindowWidth;
}

[[nodiscard]] inline std::uint32_t effective_window_height(const DesktopCliOptions& options) {
  return options.height_given ? options.height : kDefaultWindowHeight;
}

// Parses the arguments after argv[0]. Rejects unknown flags, missing values, and counts that are
// negative, zero, malformed, or out of range.
[[nodiscard]] CliParseResult parse_cli(std::span<const std::string_view> args);

// A decimal integer in [min_value, max_value] with no sign, spaces, or trailing characters.
[[nodiscard]] std::optional<std::uint32_t>
parse_bounded_u32(std::string_view text, std::uint32_t min_value, std::uint32_t max_value);

// The engine a window starts with: --engine when given, otherwise the stored style. Auto also when
// the Spectrum style's engine is not built.
[[nodiscard]] EngineChoice startup_engine(const DesktopCliOptions& options, core::VisualStyle style,
                                          bool native_built);

// Where likes and bans are stored: --prefs, otherwise preferences.json next to the manifest.
[[nodiscard]] std::filesystem::path preferences_path(const DesktopCliOptions& options,
                                                     const std::filesystem::path& manifest);

// settings.json in the same directory.
[[nodiscard]] std::filesystem::path settings_path(const DesktopCliOptions& options,
                                                  const std::filesystem::path& manifest);

[[nodiscard]] std::string_view engine_choice_name(EngineChoice choice);

[[nodiscard]] std::string usage_text();

} // namespace spectrae::hosts::desktop
