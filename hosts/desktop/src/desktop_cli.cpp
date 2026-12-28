#include "hosts/desktop/desktop_cli.hpp"

#include <charconv>
#include <cstddef>
#include <format>
#include <system_error>

namespace spectrae::hosts::desktop {

std::optional<std::uint32_t> parse_bounded_u32(std::string_view text, std::uint32_t min_value,
                                               std::uint32_t max_value) {
  if (text.empty() || text.front() < '0' || text.front() > '9') {
    return std::nullopt;
  }
  std::uint64_t value = 0;
  const char* end = text.data() + text.size();
  const auto [ptr, ec] = std::from_chars(text.data(), end, value);
  if (ec != std::errc{} || ptr != end || value < min_value || value > max_value) {
    return std::nullopt;
  }
  return static_cast<std::uint32_t>(value);
}

std::filesystem::path preferences_path(const DesktopCliOptions& options,
                                       const std::filesystem::path& manifest) {
  return options.prefs.value_or(manifest.parent_path() / "preferences.json");
}

std::filesystem::path settings_path(const DesktopCliOptions& options,
                                    const std::filesystem::path& manifest) {
  return preferences_path(options, manifest).parent_path() / "settings.json";
}

namespace {

// Windows starts a screensaver with /s, /p HWND, /p:HWND, /c, or /c:HWND, in either case and with
// - or /. Returns the letter, lower case, and whether a :value followed it.
std::optional<char> screensaver_switch(std::string_view arg, bool& has_value) {
  if (arg.size() < 2 || (arg[0] != '/' && arg[0] != '-')) {
    return std::nullopt;
  }
  const char letter = static_cast<char>(arg[1] | 0x20); // ASCII lower case.
  if (letter != 's' && letter != 'p' && letter != 'c') {
    return std::nullopt;
  }
  if (arg.size() == 2) {
    has_value = false;
    return letter;
  }
  if (arg[2] == ':' && arg.size() > 3) {
    has_value = true;
    return letter;
  }
  return std::nullopt;
}

} // namespace

std::string_view engine_choice_name(EngineChoice choice) {
  switch (choice) {
  case EngineChoice::Auto:
    return "auto";
  case EngineChoice::Native:
    return "native";
  case EngineChoice::ProjectM:
    return "projectm";
  case EngineChoice::None:
    return "none";
  }
  return "auto";
}

std::string usage_text() {
  return "usage: spectrae_desktop [--windowed|--fullscreen|--screensaver] [--width W] [--height "
         "H]\n"
         "                        [--engine auto|native|projectm|none] [--audio live|synthetic|"
         "PATH.wav]\n"
         "                        [--manifest PATH] [--prefs PATH] [--presets-dir DIR]\n"
         "                        [--import PATH]... [--frames N] [--out TELEMETRY.json]\n"
         "       spectrae_desktop --selftest [--frames N] [--width W] [--height H] [--out PATH]\n"
         "                        [--screenshot PATH.png] [--engine ...] [--audio ...]\n"
         "                        [--manifest PATH]\n"
         "       spectrae_desktop /s | /p HWND | /c   (as a Windows screensaver, Spectrae.scr)\n"
         "\n"
         "keys: F/F11 fullscreen, H toggle overlay, Space/Tab/click show overlay,\n"
         "      Tab moves the focus, Enter/Space press it, Right/N next, Left/P previous,\n"
         "      L lock, V favorite, B ban, D preset list,\n"
         "      Esc close list > hide overlay > quit, Q quit\n";
}

CliParseResult parse_cli(std::span<const std::string_view> args) {
  DesktopCliOptions opts;
  const auto fail = [](std::string message) { return CliParseResult{std::nullopt, message}; };

  for (std::size_t i = 0; i < args.size(); ++i) {
    const std::string_view arg = args[i];
    const auto value = [&]() -> std::optional<std::string_view> {
      if (i + 1 >= args.size()) {
        return std::nullopt;
      }
      return args[++i];
    };
    const auto bounded = [&](std::uint32_t& out, std::uint32_t lo, std::uint32_t hi) -> bool {
      const std::optional<std::string_view> text = value();
      if (!text) {
        return false;
      }
      const std::optional<std::uint32_t> parsed = parse_bounded_u32(*text, lo, hi);
      if (!parsed) {
        return false;
      }
      out = *parsed;
      return true;
    };

    bool switch_value = false;
    if (const std::optional<char> letter = screensaver_switch(arg, switch_value)) {
      if (*letter == 's') {
        if (switch_value) {
          return fail(std::format("unknown argument: {}", arg));
        }
        opts.screensaver = true;
      } else if (*letter == 'p') {
        // The window handle to draw the preview into: given, but not used yet.
        if (!switch_value && !value()) {
          return fail("/p needs a window handle");
        }
        opts.screensaver_preview = true;
      } else {
        opts.fullscreen = false; // Settings: the app in a window.
      }
    } else if (arg == "-h" || arg == "--help") {
      opts.show_help = true;
    } else if (arg == "--selftest") {
      opts.selftest = true;
    } else if (arg == "--screensaver") {
      opts.screensaver = true;
    } else if (arg == "--windowed") {
      opts.fullscreen = false;
    } else if (arg == "--fullscreen") {
      opts.fullscreen = true;
    } else if (arg == "--frames") {
      if (!bounded(opts.frames, 1, kMaxFrames)) {
        return fail(std::format("--frames needs an integer in [1, {}]", kMaxFrames));
      }
      opts.frames_given = true;
    } else if (arg == "--width") {
      if (!bounded(opts.width, kMinDimension, kMaxDimension)) {
        return fail(
            std::format("--width needs an integer in [{}, {}]", kMinDimension, kMaxDimension));
      }
      opts.width_given = true;
    } else if (arg == "--height") {
      if (!bounded(opts.height, kMinDimension, kMaxDimension)) {
        return fail(
            std::format("--height needs an integer in [{}, {}]", kMinDimension, kMaxDimension));
      }
      opts.height_given = true;
    } else if (arg == "--engine") {
      const std::optional<std::string_view> name = value();
      if (name == "auto") {
        opts.engine = EngineChoice::Auto;
      } else if (name == "native") {
        opts.engine = EngineChoice::Native;
      } else if (name == "projectm") {
        opts.engine = EngineChoice::ProjectM;
      } else if (name == "none") {
        opts.engine = EngineChoice::None;
      } else {
        return fail("--engine needs auto, native, projectm, or none");
      }
    } else if (arg == "--audio" || arg == "--manifest" || arg == "--prefs" ||
               arg == "--presets-dir" || arg == "--out" || arg == "--screenshot" ||
               arg == "--import") {
      const std::optional<std::string_view> text = value();
      if (!text || text->empty()) {
        return fail(std::format("{} needs a value", arg));
      }
      if (arg == "--audio") {
        opts.audio = std::string(*text);
      } else if (arg == "--manifest") {
        opts.manifest = std::filesystem::path(*text);
      } else if (arg == "--prefs") {
        opts.prefs = std::filesystem::path(*text);
      } else if (arg == "--presets-dir") {
        opts.presets_dir = std::filesystem::path(*text);
      } else if (arg == "--screenshot") {
        opts.screenshot = std::filesystem::path(*text);
      } else if (arg == "--import") {
        opts.import_paths.emplace_back(*text);
      } else {
        opts.out = std::filesystem::path(*text);
        opts.out_given = true;
      }
    } else {
      return fail(std::format("unknown argument: {}", arg));
    }
  }

  if ((opts.prefs || opts.presets_dir) && !opts.manifest) {
    return fail("--prefs and --presets-dir need --manifest");
  }
  if (opts.screensaver && opts.selftest) {
    return fail("--screensaver does not go with --selftest");
  }
  if (opts.screensaver) {
    opts.fullscreen = true;
  }
  return CliParseResult{opts, {}};
}

} // namespace spectrae::hosts::desktop
