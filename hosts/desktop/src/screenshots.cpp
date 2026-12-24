// spectrae_screenshots: renders the pictures of the README, the website, the Play listing, and the
// UI spec headlessly. ./x screenshots runs it. Each one is the real controller, overlay, and engine
// after some seconds of synthetic music, as in the --selftest.

#include "runtime.hpp"

#include "adapters/render_gl/headless_egl.hpp"
#include "adapters/render_gl/offscreen_framebuffer.hpp"
#include "hosts/desktop/background_images.hpp"
#include "hosts/desktop/desktop_controller.hpp"
#include "hosts/desktop/gl_compositor.hpp"
#include "hosts/desktop/gl_overlay_renderer.hpp"
#include "ports/i_media_control.hpp"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#define STBI_WRITE_NO_STDIO
#include <stb_image_write.h>

#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace spectrae::hosts::desktop {
namespace {

namespace fs = std::filesystem;
using adapters::render_gl::ImageBuffer;
using adapters::render_gl::OffscreenFramebuffer;
using ui::InputMode;
using ui::UiAction;
using ui::UiScreen;

constexpr int kFps = 60;

using Script = std::function<void(DesktopController&)>;

struct Shot {
  std::string file; // Below the repository's root.
  ui::Viewport viewport;
  InputMode input = InputMode::Touch;
  std::string visual{}; // Part of the preset's id.
  // Of the visual before the picture; the countdown shows 20 minus this. llvmpipe draws at most a
  // few frames per second at these sizes, and Spectrae's own visuals need no time to build up.
  int seconds = 1;
  Script open{}; // Runs a second before the picture, so that everything has moved in.
  bool sound = true;
  bool first_run = false;
};

ui::Viewport size(std::uint32_t width, std::uint32_t height, float density = 1.0F) {
  return {.name = "screenshot", .width = width, .height = height, .density_scale = density};
}

ui::Viewport tv() {
  ui::Viewport viewport = size(1280, 720);
  viewport.is_tv = true;
  return viewport;
}

Script screen(UiScreen which) {
  return [which](DesktopController& c) { c.dispatch(UiAction::OpenScreen, {.screen = which}); };
}

std::vector<Shot> shots() {
  const Script controls = screen(UiScreen::Controls);
  const Script library = screen(UiScreen::Library);
  const ui::Viewport desktop = size(1280, 720);
  const ui::Viewport phone = size(720, 1600, 2.0F);
  const ui::Viewport store = size(1080, 1920, 2.625F);
  const ui::Viewport mockup = size(390, 844);
  const ui::Viewport foldable = size(750, 832);
  const std::string images = "docs/images/";
  // Only Spectrae's own visuals and no thumbnails: see docs/play/README.md.
  const std::string play = "docs/play/graphics/";
  const std::string spec = "docs/ui/mockups/";
  return {
      {images + "desktop-controls.jpg", desktop, InputMode::Pointer, "future_engines", 5, controls},
      {images + "desktop-library.jpg", desktop, InputMode::Pointer, "That_is_", 5, library},
      {images + "phone-controls.jpg", phone, InputMode::Touch, "Cerebral_Demons", 5, controls},
      {images + "phone-library.jpg", phone, InputMode::Touch, "Mash-Up_Sphere", 5, library},

      {play + "phone-2-controls.jpg", store, InputMode::Touch, "Event_Horizon", 2, controls},
      {.file = play + "phone-3-first-run.jpg", .viewport = store, .first_run = true},
      {play + "phone-4-sound-source.jpg", store, InputMode::Touch, "Silk_Threads", 2,
       screen(UiScreen::SoundSource)},
      {play + "phone-5-settings.jpg", store, InputMode::Touch, "Lotus", 1,
       screen(UiScreen::Settings)},
      {play + "phone-6-landscape.jpg", size(1920, 1080, 2.0F), InputMode::Touch, "Lotus", 2,
       controls},

      {spec + "phone-controls.jpg", mockup, InputMode::Touch, "molten_glass", 5, controls},
      {spec + "phone-library.jpg", mockup, InputMode::Touch, "molten_glass", 5, library},
      {spec + "phone-mood.jpg", mockup, InputMode::Touch, "Mashup_13_", 5, screen(UiScreen::Mood)},
      {spec + "phone-settings.jpg", mockup, InputMode::Touch, "Lotus", 1,
       screen(UiScreen::Settings)},
      {.file = spec + "phone-first-run.jpg", .viewport = mockup, .first_run = true},
      {.file = spec + "phone-no-sound.jpg",
       .viewport = mockup,
       .visual = "Cerebral_Demons",
       .seconds = 12,
       .sound = false},
      {spec + "phone-landscape.jpg", size(844, 390), InputMode::Touch, "Planet_escher", 5,
       [](DesktopController& c) {
         c.dispatch(UiAction::ShowOverlay);
         c.dispatch(UiAction::ToggleLock);
       }},
      {spec + "foldable-controls.jpg", foldable, InputMode::Touch, "molten_glass", 5, controls},
      {spec + "foldable-library.jpg", foldable, InputMode::Touch, "molten_glass", 5, library},
      {spec + "desktop-controls.jpg", size(1280, 800), InputMode::Pointer, "Mashup_13_", 5,
       controls},
      {spec + "tv-controls.jpg", tv(), InputMode::DPad, "Mashup_13_", 5, controls},
      {spec + "tv-library.jpg", tv(), InputMode::DPad, "Mash-Up_Sphere", 5, library},
      {spec + "tv-start.jpg", tv(), InputMode::DPad, "Fractical_dancer_v2d", 5,
       [](DesktopController& c) { c.show_start_hint(); }},
  };
}

// Loads at once, unlike BackgroundImages, so no card is still empty in the picture.
class Images final : public ui::IImageProvider {
public:
  explicit Images(fs::path pack) : load_(image_files_in(std::move(pack))) {}
  const ui::RgbaImage* find_image(std::string_view key) override {
    const std::string name(key);
    const auto [it, added] = images_.try_emplace(name);
    if (added) {
      it->second = load_(name);
    }
    return it->second ? &*it->second : nullptr;
  }

private:
  ImageSource load_;
  std::map<std::string, std::optional<ui::RgbaImage>> images_;
};

// Android knows that music is playing, Windows does not.
class Music final : public ports::IMediaControl {
public:
  explicit Music(std::optional<bool> playing) : playing_(playing) {}
  void send(ports::MediaCommand /*command*/) override {}
  std::optional<bool> is_playing() override {
    return playing_;
  }

private:
  std::optional<bool> playing_;
};

void write_jpeg(const fs::path& path, const ImageBuffer& image) {
  fs::create_directories(path.parent_path());
  std::ofstream out(path, std::ios::binary);
  const auto write = [](void* file, void* data, int bytes) {
    static_cast<std::ofstream*>(file)->write(static_cast<const char*>(data), bytes);
  };
  if (stbi_write_jpg_to_func(write, &out, static_cast<int>(image.width),
                             static_cast<int>(image.height), 4, image.rgba.data(), 90) == 0 ||
      !out.flush()) {
    throw std::runtime_error("cannot write " + path.string());
  }
}

std::string id_of(const app::Director& director, std::string_view part) {
  for (const core::PresetMetadata& preset : director.catalog().presets()) {
    if (preset.id.find(part) != std::string::npos) {
      return preset.id;
    }
  }
  throw std::runtime_error("no preset matches " + std::string(part));
}

ImageBuffer render(const Shot& shot, const DesktopCliOptions& options) {
  const std::uint32_t w = shot.viewport.width;
  const std::uint32_t h = shot.viewport.height;
  OffscreenFramebuffer output(w, h);
  OffscreenFramebuffer internal(w, h);
  Images images(options.manifest->parent_path());
  GlOverlayRenderer overlay(&images);
  Music music(shot.input == InputMode::Touch ? std::optional(true) : std::nullopt);
  const AudioSetup audio = make_audio(options);
  ports::FixedClock clock(1.0 / kFps);

  core::UserSettings settings;
  settings.photosensitivity_accepted = settings.first_run_done = !shot.first_run;
  const std::unique_ptr<Pipeline> pipeline = make_pipeline(
      EngineKind::ProjectM, options, clock, shot.sound ? audio.source.get() : nullptr, 1, settings);
  app::Director& director = pipeline->session->director();
  for (const std::string_view liked : {"Crystal_Run", "molten_glass", "Curly_Que", "submarine"}) {
    director.set_favorite(id_of(director, liked), true);
  }

  DesktopController controller;
  controller.set_viewport(shot.viewport);
  controller.set_input_mode(shot.input);
  controller.set_settings(settings);
  controller.set_audio_label("AUDIO: VISUALIZER(0)");
  controller.set_microphone_supported(shot.input == InputMode::Touch);
  controller.set_media_control(shot.viewport.is_tv ? nullptr : &music);
  controller.set_no_sound_enabled(!shot.sound);
  controller.bind_director(&director);
  if (shot.first_run) {
    controller.show_first_run_if_needed();
  } else {
    director.select_preset(id_of(director, shot.visual));
    // Again as a hard cut: the blend starts from projectM's own idle picture and takes 3 seconds.
    const core::PresetMetadata& preset = *director.current_preset();
    if (!pipeline->engine->load_preset({preset.id, preset.path}, {})) {
      throw std::runtime_error("cannot load " + preset.id);
    }
  }

  const int frames = shot.seconds * kFps;
  for (int frame = 0; frame < frames; ++frame) {
    if (frame == frames - kFps && shot.open) {
      shot.open(controller);
    }
    controller.tick(1.0 / kFps);
    if (controller.visual_covered()) {
      pipeline->session->tick_covered();
    } else {
      pipeline->session->tick({internal.target().framebuffer, w, h});
      const app::Dimensions drawn = director.internal_dimensions(w, h);
      GlCompositor::blit(internal.target().framebuffer, drawn.width, drawn.height,
                         output.target().framebuffer, w, h);
    }
    if (controller.state().has_content()) {
      overlay.set_frame({output.target().framebuffer, w, h}, controller.revision());
      overlay.render_overlay(controller.state(), shot.viewport, shot.input);
    }
  }
  controller.bind_director(nullptr);
  return output.read_pixels();
}

// Renders every `count`th picture from `index` on, so that several processes share the work.
int run(const fs::path& root, std::string_view filter, std::size_t index, std::size_t count) {
  DesktopCliOptions options;
  options.selftest = true; // No imported visuals, and synthetic sound.
  options.manifest = root / "hosts/android/app/src/main/assets/presets/manifest.json";
  options.prefs = root / std::format("out/screenshots/{}/preferences.json", index);
  fs::create_directories(options.prefs->parent_path());
  fs::remove(*options.prefs); // The likes of an earlier run.
  const adapters::render_gl::HeadlessEglContext context;
  std::size_t matched = 0;
  for (const Shot& shot : shots()) {
    if (shot.file.find(filter) == std::string::npos || matched++ % count != index) {
      continue;
    }
    write_jpeg(root / shot.file, render(shot, options));
    std::cout << shot.file << std::endl;
  }
  return 0;
}

} // namespace
} // namespace spectrae::hosts::desktop

int main(int argc, char** argv) {
  if (argc != 5) {
    std::cerr << "Usage: spectrae_screenshots REPO_ROOT FILTER INDEX COUNT\n";
    return 2;
  }
  try {
    return spectrae::hosts::desktop::run(argv[1], argv[2], std::stoul(argv[3]),
                                         std::stoul(argv[4]));
  } catch (const std::exception& e) {
    std::cerr << "spectrae_screenshots: " << e.what() << '\n';
    return 1;
  }
}
