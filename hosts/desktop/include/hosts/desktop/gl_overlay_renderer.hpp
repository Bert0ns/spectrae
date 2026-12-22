#pragma once

#include "ui/draw_list.hpp"
#include "ui/i_image_provider.hpp"
#include "ui/i_ui_overlay_renderer.hpp"
#include "ui/theme.hpp"
#include "ui/ui_state.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>

namespace spectrae::hosts::desktop {

// Draws the overlay on the GPU at native resolution (ADR-0006), on GLES 3.0 and OpenGL 3.3 Core.
// Shapes come from signed distances in one shader, glyphs and icons from one R8 atlas, and
// thumbnails and the logo from their own RGBA textures, so only new glyphs and images are ever
// uploaded. The result matches SoftwareOverlayRenderer, apart from the rounding of colors and the
// filter of scaled images.
//
// Needs a current context for its lifetime and throws std::runtime_error if a GL call fails. After
// a lost context, destroy it and build a new one. It leaves blending off and nothing bound, as the
// engines and GlCompositor expect.
class GlOverlayRenderer final : public ui::IUiOverlayRenderer {
public:
  // Textures of images from the provider, mipmaps included. The least recently drawn ones go first.
  static constexpr std::size_t kMaxImageBytes = std::size_t{24} * 1024U * 1024U;
  static constexpr int kMaxImageUploadsPerFrame = 2;

  struct Target {
    std::uint32_t framebuffer = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
  };

  // Counted since the renderer was built.
  struct Stats {
    std::uint64_t layouts = 0; // Draw lists turned into geometry.
    std::uint64_t draw_calls = 0;
    std::uint64_t texture_uploads = 0;
    std::uint64_t image_uploads = 0;   // The part of them that is thumbnails and the logo.
    double image_upload_ms = 0.0;      // CPU time of those.
    std::uint64_t atlas_overflows = 0; // Rebuilds where glyphs or icons still did not fit.
  };

  // `images`, if given, must outlive the renderer.
  explicit GlOverlayRenderer(ui::IImageProvider* images = nullptr,
                             const ui::UiTheme& theme = ui::default_dark_theme());
  ~GlOverlayRenderer() override;
  GlOverlayRenderer(const GlOverlayRenderer&) = delete;
  GlOverlayRenderer& operator=(const GlOverlayRenderer&) = delete;

  // Where the next draws go, and DesktopController::revision(): render_overlay() computes the
  // layout only when the revision, the viewport, or the input mode differs from the last time.
  void set_frame(const Target& target, std::uint64_t revision);
  void render_overlay(const ui::UiState& state, const ui::Viewport& viewport,
                      ui::InputMode mode) override;

  // The two halves of render_overlay(): replace what is drawn, and draw it with the current values
  // of the animations. The list is stretched over the target.
  void set_draw_list(ui::DrawList list);
  void draw(const ui::AnimationValues& animation);

  [[nodiscard]] const Stats& stats() const;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace spectrae::hosts::desktop
