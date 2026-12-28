#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace spectrae::hosts::desktop {

enum class EngineChoice : std::uint8_t {
  Auto,     // projectM with Spectrum bars when built, otherwise the native engine.
  Native,   // NativeShaderEngine.
  ProjectM, // ProjectMEngine with Spectrum bars (needs SPECTRAE_ENABLE_PROJECTM).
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
  // --screensaver or Windows /s: full screen, no controls, and the first input quits.
  bool screensaver = false;
  // Windows /p HWND: the preview in Screen Saver Settings. The host draws nothing and exits.
  bool screensaver_preview = false;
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

// A screensaver quits when the pointer moves this far, in SDL window coordinates, from where it was
// first seen. Smaller moves are the jitter of a mouse on a desk, or the motion event a new window
// gets.
inline constexpr float kScreensaverMotionQuitPx = 8.0F;

// Decides when a screensaver quits on pointer motion.
class ScreensaverMotion {
public:
  // Returns true when the pointer is far enough from its first position to quit.
  [[nodiscard]] bool moved(float x, float y) noexcept {
    if (!anchored_) {
      anchored_ = true;
      x0_ = x;
      y0_ = y;
      return false;
    }
    const float dx = x - x0_;
    const float dy = y - y0_;
    return dx * dx + dy * dy >= kScreensaverMotionQuitPx * kScreensaverMotionQuitPx;
  }

  // The next position becomes the new anchor.
  void reset() noexcept {
    anchored_ = false;
  }

private:
  bool anchored_ = false;
  float x0_ = 0.0F;
  float y0_ = 0.0F;
};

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

// Where likes and bans are stored: --prefs, otherwise preferences.json next to the manifest.
[[nodiscard]] std::filesystem::path preferences_path(const DesktopCliOptions& options,
                                                     const std::filesystem::path& manifest);

// settings.json in the same directory.
[[nodiscard]] std::filesystem::path settings_path(const DesktopCliOptions& options,
                                                  const std::filesystem::path& manifest);

[[nodiscard]] std::string_view engine_choice_name(EngineChoice choice);

[[nodiscard]] std::string usage_text();

} // namespace spectrae::hosts::desktop
