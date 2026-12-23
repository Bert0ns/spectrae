#pragma once

#include <array>
#include <cstdint>

namespace spectrae::adapters::engine_projectm {

// Keeps the last two pictures and draws a mix of them. Needs the GL context for every call and for
// destruction; allocates nothing before resize().
class FrameBlender {
public:
  FrameBlender() = default;
  ~FrameBlender();
  FrameBlender(const FrameBlender&) = delete;
  FrameBlender& operator=(const FrameBlender&) = delete;

  // Returns false if the size was right already. Otherwise both pictures are gone.
  bool resize(std::uint32_t width, std::uint32_t height);
  // Makes the newest picture the older one and returns the framebuffer for its replacement.
  std::uint32_t next_picture();
  // The next picture has none before it to mix with.
  void forget() {
    count_ = 0;
  }
  // `blend` 1 draws the newest picture, 0 the one before if there is one. Needs a picture.
  void draw(double blend, std::uint32_t target_framebuffer);

private:
  struct Picture {
    unsigned int texture = 0;
    unsigned int framebuffer = 0;
  };

  void create_program();
  void delete_pictures();

  std::array<Picture, 2> pictures_{};
  std::size_t newest_ = 0;
  int count_ = 0; // Pictures that may be shown.
  std::uint32_t width_ = 0;
  std::uint32_t height_ = 0;
  unsigned int program_ = 0;
  unsigned int vertex_array_ = 0;
  int u_blend_ = -1;
};

} // namespace spectrae::adapters::engine_projectm
