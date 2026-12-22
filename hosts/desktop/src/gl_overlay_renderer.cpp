#include "hosts/desktop/gl_overlay_renderer.hpp"

#include "hosts/desktop/host_support.hpp"
#include "spectrae_gl/gl.hpp"
#include "ui/glyphs.hpp"
#include "ui/icons.hpp"
#include "ui/layout.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <format>
#include <iostream>
#include <limits>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

namespace spectrae::hosts::desktop {
namespace {

// Every shape is one instance of a four-vertex strip, in pixels of the draw list from the top left.
// The quad is already cut to the clip rectangle, so clipping never splits a batch.
// a_params.x is the Kind below and a_params.w is the command's Surface; the others depend on the
// kind, as noted at the functions that add them.
constexpr const char* kVertexShader = R"(
layout(location = 0) in vec4 a_bounds;
layout(location = 1) in vec4 a_shape;
layout(location = 2) in vec4 a_params;
layout(location = 3) in vec4 a_uv;
layout(location = 4) in vec4 a_fill;
layout(location = 5) in vec4 a_border;
uniform vec2 u_size;
uniform float u_animation[1]; // By AnimationTag.
uniform vec2 u_reveals[SURFACE_COUNT]; // Opacity and offset, by Surface.
out vec2 v_pos;
flat out vec4 v_shape;
flat out vec4 v_params;
flat out vec4 v_uv;
flat out vec4 v_fill;
flat out vec4 v_border;
void main() {
  v_pos = mix(a_bounds.xy, a_bounds.zw, vec2(float(gl_VertexID & 1), float(gl_VertexID >> 1)));
  v_shape = a_shape;
  v_params = a_params;
  v_uv = a_uv;
  v_fill = vec4(a_fill.rgb * a_fill.a, a_fill.a);
  v_border = vec4(a_border.rgb * a_border.a, a_border.a);
  vec2 reveal = u_reveals[int(a_params.w)];
  v_fill *= reveal.x;
  v_border *= reveal.x;
  // Only the quad moves: the fragment shader works in the list's place.
  vec2 pos = v_pos + vec2(0.0, reveal.y);
  vec2 ndc = pos / u_size * 2.0 - 1.0;
  gl_Position = vec4(ndc.x, -ndc.y, 0.0, 1.0);
  if (int(a_params.x) == 3) {
    float sweep = u_animation[int(a_params.z)];
    float half_sweep = sweep * 3.14159265358979;
    float middle = a_params.y + half_sweep;
    v_params.y = half_sweep;
    v_uv = vec4(cos(middle), sin(middle), a_shape.z * cos(half_sweep), a_shape.z * sin(half_sweep));
    if (sweep <= 0.0) {
      gl_Position = vec4(2.0, 2.0, 2.0, 1.0); // Nothing, not even the caps.
    }
  }
}
)";

// The distances and coverage are those of ui/src/software_raster.cpp.
constexpr const char* kFragmentShader = R"(
#ifdef GL_ES
precision highp float;
precision highp int;
#endif
uniform sampler2D u_atlas;
uniform sampler2D u_image;
in vec2 v_pos;
flat in vec4 v_shape;
flat in vec4 v_params;
flat in vec4 v_uv;
flat in vec4 v_fill;
flat in vec4 v_border;
out vec4 o_color;

float coverage(float d) {
  return clamp(0.5 - d, 0.0, 1.0);
}

float rounded_box() {
  vec2 d = abs(v_pos - v_shape.xy) - (v_shape.zw - v_params.y);
  return length(max(d, 0.0)) + min(max(d.x, d.y), 0.0) - v_params.y;
}

void main() {
  int kind = int(v_params.x);
  if (kind == 0) {
    float d = rounded_box();
    float outer = coverage(d);
    float inner = v_params.z > 0.0 ? coverage(d + v_params.z) : outer;
    o_color = v_fill * inner + v_border * (outer - inner);
  } else if (kind == 1) {
    o_color = v_fill * texelFetch(u_atlas, ivec2(floor(v_pos + v_uv.xy)), 0).r;
  } else if (kind == 2) {
    vec4 color = textureLod(u_image, v_uv.xy + v_pos * v_uv.zw, v_params.z);
    o_color = color * (coverage(rounded_box()) * v_fill.a);
  } else {
    vec2 p = v_pos - v_shape.xy;
    float d = abs(length(p) - v_shape.z) - v_shape.w;
    // Turned so the middle of the arc points right, and folded along that axis.
    vec2 q = vec2(dot(p, v_uv.xy), abs(p.y * v_uv.x - p.x * v_uv.y));
    if (v_params.y < 3.14159 && atan(q.y, q.x) > v_params.y) {
      d = distance(q, v_uv.zw) - v_shape.w;
    }
    o_color = v_fill * coverage(d);
  }
}
)";

enum class Kind : std::uint8_t { Rect = 0, Mask = 1, Image = 2, Arc = 3 };

struct Instance {
  std::array<float, 4> bounds{}; // Left, top, right, bottom.
  std::array<float, 4> shape{};  // Center and half size; for an arc center, radius, half stroke.
  std::array<float, 4> params{};
  std::array<float, 4> uv{};
  ui::ColorRgba fill{};
  ui::ColorRgba border{};
};
static_assert(sizeof(Instance) == 72U);

void check_gl(const char* what) {
  const GLenum err = glGetError();
  if (err != GL_NO_ERROR) {
    throw std::runtime_error(std::format("GL error 0x{:04x} in {}", err, what));
  }
}

GLuint compile(GLenum type, const char* source) {
  const GLuint shader = glCreateShader(type);
  const std::array<const char*, 2> parts{gl::glsl_version_line(gl::current_version()), source};
  glShaderSource(shader, static_cast<GLsizei>(parts.size()), parts.data(), nullptr);
  glCompileShader(shader);
  GLint ok = GL_FALSE;
  glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
  if (ok != GL_TRUE) {
    std::array<char, 1024> log{};
    glGetShaderInfoLog(shader, static_cast<GLsizei>(log.size()), nullptr, log.data());
    glDeleteShader(shader);
    throw std::runtime_error(std::string("overlay shader: ") + log.data());
  }
  return shader;
}

struct ScopedShader {
  GLuint id = 0;
  explicit ScopedShader(GLuint shader) : id(shader) {}
  ~ScopedShader() {
    glDeleteShader(id);
  }
  ScopedShader(const ScopedShader&) = delete;
  ScopedShader& operator=(const ScopedShader&) = delete;
};

// Tightly packed rows, whatever an engine left behind.
void set_unpack_state(GLint alignment) {
  glPixelStorei(GL_UNPACK_ALIGNMENT, alignment);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
  glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
  glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
}

GLuint make_texture(GLint min_filter, GLint mag_filter) {
  GLuint texture = 0;
  glGenTextures(1, &texture);
  glBindTexture(GL_TEXTURE_2D, texture);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, min_filter);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, mag_filter);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  return texture;
}

// Coverage masks of glyphs and icons, packed in shelves. New ones collect in a copy in memory, and
// the rows they touch go to the GPU in one upload.
class Atlas {
public:
  static constexpr int kWidth = 2048; // Every GLES 3.0 device has this size.
  static constexpr int kHeight = 2048;

  struct Slot {
    int x = 0;
    int y = 0;
    int left = 0; // From the pen or the icon's corner to the mask.
    int top = 0;
    int width = 0;
    int height = 0;
  };
  // Glyphs: style, glyph, density, subpixel step. Icons: -1, icon, size, 0.
  using Key = std::tuple<int, int, float, int>;

  Atlas() : pixels_(static_cast<std::size_t>(kWidth) * kHeight) {}

  [[nodiscard]] const Slot* find(const Key& key) const {
    const auto it = slots_.find(key);
    return it != slots_.end() ? &it->second : nullptr;
  }

  // Copies `slot.width` x `slot.height` values; `at(x, y)` is the coverage. Null when it is full.
  template <typename Coverage> const Slot* add(const Key& key, Slot slot, Coverage at) {
    if (slot.width > kWidth || slot.height > kHeight) {
      return nullptr;
    }
    if (slot.width > 0 && slot.height > 0) {
      int shelf_x = shelf_x_;
      int shelf_y = shelf_y_;
      int shelf_height = shelf_height_;
      if (shelf_x + slot.width > kWidth) {
        shelf_x = 0;
        shelf_y += shelf_height;
        shelf_height = 0;
      }
      if (shelf_y + slot.height > kHeight) {
        return nullptr;
      }
      slot.x = shelf_x;
      slot.y = shelf_y;
      shelf_x_ = shelf_x + slot.width;
      shelf_y_ = shelf_y;
      shelf_height_ = std::max(shelf_height, slot.height);
      for (int y = 0; y < slot.height; ++y) {
        for (int x = 0; x < slot.width; ++x) {
          pixels_[offset(slot.x + x, slot.y + y)] = at(x, y);
        }
      }
      dirty_begin_ = std::min(dirty_begin_, slot.y);
      dirty_end_ = std::max(dirty_end_, slot.y + slot.height);
    }
    return &slots_.emplace(key, slot).first->second;
  }

  [[nodiscard]] bool empty() const {
    return slots_.empty();
  }

  void clear() {
    slots_.clear();
    shelf_x_ = 0;
    shelf_y_ = 0;
    shelf_height_ = 0;
  }

  // Uploads the rows changed since the last call into the bound texture. False if there are none.
  bool upload() {
    if (dirty_begin_ >= dirty_end_) {
      return false;
    }
    set_unpack_state(1);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, dirty_begin_, kWidth, dirty_end_ - dirty_begin_, GL_RED,
                    GL_UNSIGNED_BYTE, &pixels_[offset(0, dirty_begin_)]);
    set_unpack_state(4);
    dirty_begin_ = kHeight;
    dirty_end_ = 0;
    return true;
  }

private:
  static std::size_t offset(int x, int y) {
    return static_cast<std::size_t>(y) * kWidth + static_cast<std::size_t>(x);
  }

  std::vector<std::uint8_t> pixels_;
  std::map<Key, Slot> slots_;
  int shelf_x_ = 0;
  int shelf_y_ = 0;
  int shelf_height_ = 0;
  int dirty_begin_ = kHeight;
  int dirty_end_ = 0;
};

bool is_finite(const ui::Rect& r) {
  return std::isfinite(r.x) && std::isfinite(r.y) && std::isfinite(r.w) && std::isfinite(r.h);
}

// The whole pixels `rect` touches between `top` and the other edges of a canvas of `width` x
// `height`, inside `clip`.
std::optional<std::array<float, 4>> touched_pixels(const ui::Rect& rect,
                                                   const std::optional<ui::Rect>& clip, float top,
                                                   float width, float height) {
  if (!is_finite(rect) || !(rect.w > 0.0F && rect.h > 0.0F) ||
      (clip.has_value() && !is_finite(*clip))) {
    return std::nullopt;
  }
  std::array<float, 4> b{std::max(0.0F, std::floor(rect.x)), std::max(top, std::floor(rect.y)),
                         std::min(width, std::ceil(rect.x + rect.w)),
                         std::min(height, std::ceil(rect.y + rect.h))};
  if (clip.has_value()) {
    b[0] = std::max(b[0], std::floor(clip->x));
    b[1] = std::max(b[1], std::floor(clip->y));
    b[2] = std::min(b[2], std::ceil(clip->x + clip->w));
    b[3] = std::min(b[3], std::ceil(clip->y + clip->h));
  }
  if (!(b[0] < b[2] && b[1] < b[3])) {
    return std::nullopt;
  }
  return b;
}

std::array<float, 4> center_and_half_size(const ui::Rect& r) {
  return {r.x + r.w * 0.5F, r.y + r.h * 0.5F, r.w * 0.5F, r.h * 0.5F};
}

float corner_radius(const ui::Rect& rect, float radius) {
  return radius > 0.0F ? std::min({radius, rect.w * 0.5F, rect.h * 0.5F}) : 0.0F;
}

constexpr float number(Kind kind) {
  return static_cast<float>(kind);
}

} // namespace

struct GlOverlayRenderer::Impl {
  struct Texture {
    GLuint id = 0;
    float width = 0.0F;
    float height = 0.0F;
    std::size_t bytes = 0;
    std::uint64_t used_frame = 0;
  };
  // Images have size 0. The logo has no name; its size is the one it was rasterized at.
  using TextureKey = std::pair<std::string, float>;

  // An image in the draw list.
  struct ImageUse {
    TextureKey key;
    Texture* texture = nullptr; // Null while it is missing.
  };

  struct Batch {
    GLuint texture = 0; // 0 when no instance samples an image.
    std::size_t first = 0;
    std::size_t count = 0;
  };

  ui::IImageProvider* images = nullptr;
  ui::UiTheme theme;
  Stats stats;

  GLuint program = 0;
  GLint size_location = -1;
  GLint animation_location = -1;
  GLint reveals_location = -1;
  GLuint vertex_array = 0;
  GLuint buffer = 0;
  GLuint atlas_texture = 0;
  GLint max_texture_size = 0;
  Atlas atlas;
  std::map<TextureKey, Texture> textures;
  std::size_t texture_bytes = 0;

  Target target;
  std::uint64_t revision = 0;
  // What the current layout was computed for.
  std::optional<std::tuple<std::uint64_t, ui::Viewport, ui::InputMode>> layout_key;

  ui::DrawList list;
  std::vector<ImageUse> uses; // In list order.
  std::uint64_t frame = 0;

  bool stale = true;                // The geometry no longer matches the list.
  ui::Surface surface = ui::kStill; // Of the command being built.
  std::vector<Instance> instances;
  std::vector<Batch> batches;
  bool atlas_full = false;

  ~Impl() {
    for (const auto& [key, texture] : textures) {
      glDeleteTextures(1, &texture.id);
    }
    glDeleteTextures(1, &atlas_texture);
    glDeleteBuffers(1, &buffer);
    glDeleteVertexArrays(1, &vertex_array);
    glDeleteProgram(program);
  }

  // Textures
  // ---------------------------------------------------------------------------------------

  Texture* find_texture(const TextureKey& key) {
    const auto it = textures.find(key);
    if (it == textures.end()) {
      return nullptr;
    }
    it->second.used_frame = frame;
    return &it->second;
  }

  // Frees textures this frame does not draw until `bytes` more fit. False if they cannot.
  bool make_room(std::size_t bytes) {
    if (bytes > kMaxImageBytes) {
      return false;
    }
    while (texture_bytes + bytes > kMaxImageBytes) {
      auto oldest = textures.end();
      for (auto it = textures.begin(); it != textures.end(); ++it) {
        if (it->second.used_frame != frame &&
            (oldest == textures.end() || it->second.used_frame < oldest->second.used_frame)) {
          oldest = it;
        }
      }
      if (oldest == textures.end()) {
        return false;
      }
      glDeleteTextures(1, &oldest->second.id);
      texture_bytes -= oldest->second.bytes;
      textures.erase(oldest);
    }
    return true;
  }

  Texture* upload(const TextureKey& key, const ui::RgbaImage& image) {
    const auto max_side = static_cast<std::uint32_t>(max_texture_size);
    const std::size_t pixels = std::size_t{image.width} * image.height;
    if (pixels == 0U || image.width > max_side || image.height > max_side ||
        image.rgba.size() != pixels * 4U) {
      return nullptr;
    }
    const std::size_t bytes = pixels * 4U * 4U / 3U;
    if (!make_room(bytes)) {
      return nullptr;
    }
    const auto start = std::chrono::steady_clock::now();
    std::vector<std::uint8_t> premultiplied(image.rgba);
    for (std::size_t i = 0; i < premultiplied.size(); i += 4U) {
      const std::uint32_t alpha = premultiplied[i + 3U];
      for (std::size_t c = i; c < i + 3U && alpha < 255U; ++c) {
        premultiplied[c] = static_cast<std::uint8_t>((premultiplied[c] * alpha + 127U) / 255U);
      }
    }
    Texture texture{.id = make_texture(GL_LINEAR_MIPMAP_LINEAR, GL_LINEAR),
                    .width = static_cast<float>(image.width),
                    .height = static_cast<float>(image.height),
                    .bytes = bytes,
                    .used_frame = frame};
    set_unpack_state(4);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, static_cast<GLsizei>(image.width),
                 static_cast<GLsizei>(image.height), 0, GL_RGBA, GL_UNSIGNED_BYTE,
                 premultiplied.data());
    glGenerateMipmap(GL_TEXTURE_2D);
    ++stats.texture_uploads;
    ++stats.image_uploads;
    stats.image_upload_ms += elapsed_ms(start);
    texture_bytes += bytes;
    return &textures.emplace(key, texture).first->second;
  }

  // Marks the images of this frame as used, then uploads those that have become available.
  void refresh_images() {
    for (ImageUse& use : uses) {
      if (use.texture != nullptr) {
        use.texture->used_frame = frame;
      } else {
        use.texture = find_texture(use.key);
      }
    }
    int uploads_left = kMaxImageUploadsPerFrame;
    for (ImageUse& use : uses) {
      if (use.texture != nullptr) {
        continue;
      }
      if (use.key.second > 0.0F) {
        use.texture = upload(use.key, ui::icon_bitmap(ui::IconId::Logo, use.key.second));
      } else if (use.texture = find_texture(use.key); use.texture == nullptr && images != nullptr) {
        // Asks for images beyond the limit too, so they are ready for the next frames.
        const ui::RgbaImage* image = images->find_image(use.key.first);
        if (image != nullptr && uploads_left > 0) {
          use.texture = upload(use.key, *image);
          uploads_left -= use.texture != nullptr ? 1 : 0;
        }
      }
      stale = stale || use.texture != nullptr;
    }
  }

  // Geometry
  // ---------------------------------------------------------------------------------------

  // The upper edge of what can be seen. Commands that slide down start higher.
  [[nodiscard]] float top() const {
    return surface != ui::kStill ? -std::ceil(std::max(list.slide_distance, 0.0F)) : 0.0F;
  }

  void add(const Instance& instance, GLuint texture = 0) {
    if (batches.empty() ||
        (texture != 0U && batches.back().texture != 0U && batches.back().texture != texture)) {
      batches.push_back({.texture = texture, .first = instances.size()});
    } else if (texture != 0U) {
      batches.back().texture = texture;
    }
    instances.push_back(instance);
    instances.back().params[3] = static_cast<float>(surface);
    ++batches.back().count;
  }

  [[nodiscard]] std::optional<std::array<float, 4>>
  bounds_of(const ui::Rect& rect, const std::optional<ui::Rect>& clip) const {
    return touched_pixels(rect, clip, top(), static_cast<float>(list.width),
                          static_cast<float>(list.height));
  }

  // params: kind, corner radius, border width.
  void build(const ui::DrawRectCmd& cmd, ImageUse* /*use*/) {
    if (const auto bounds = bounds_of(cmd.rect, cmd.clip_rect)) {
      const float border = cmd.border_rgba.a > 0U ? std::max(cmd.border_width, 0.0F) : 0.0F;
      add({.bounds = *bounds,
           .shape = center_and_half_size(cmd.rect),
           .params = {number(Kind::Rect), corner_radius(cmd.rect, cmd.corner_radius), border},
           .fill = cmd.fill_rgba,
           .border = cmd.border_rgba});
    }
  }

  // uv: from a position to its texel in the atlas. `left` and `top` are whole pixels.
  void add_mask(const Atlas::Slot& slot, float left, float top, const std::optional<ui::Rect>& clip,
                ui::ColorRgba color) {
    const ui::Rect rect{left, top, static_cast<float>(slot.width), static_cast<float>(slot.height)};
    if (const auto bounds = bounds_of(rect, clip)) {
      add({.bounds = *bounds,
           .params = {number(Kind::Mask)},
           .uv = {static_cast<float>(slot.x) - left, static_cast<float>(slot.y) - top},
           .fill = color});
    }
  }

  void build(const ui::DrawTextCmd& cmd, ImageUse* /*use*/) {
    if (!std::isfinite(cmd.x) || !std::isfinite(cmd.y)) {
      return;
    }
    std::optional<ui::Rect> clip = cmd.clip_rect;
    if (cmd.max_width > 0.0F) {
      const float end = cmd.x + cmd.max_width;
      if (clip.has_value()) {
        clip->w = std::min(clip->x + clip->w, end) - clip->x;
      } else {
        clip = ui::Rect{0.0F, top(), end, static_cast<float>(list.height) - top()};
      }
    }
    // The same quarter and whole pixels as SoftwareOverlayRenderer.
    constexpr auto kSteps = static_cast<float>(ui::kSubpixelSteps);
    const float base_y = std::round(cmd.y + ui::baseline(cmd.style, cmd.density));
    for (const ui::PlacedGlyph& glyph : ui::place_glyphs(cmd.style, cmd.text, cmd.density)) {
      const float pen_x = std::round((cmd.x + glyph.x) * kSteps) / kSteps;
      if (!std::isfinite(pen_x)) {
        break;
      }
      const float whole_x = std::floor(pen_x);
      const auto subpixel = static_cast<int>((pen_x - whole_x) * kSteps);
      const Atlas::Key key{static_cast<int>(cmd.style), glyph.index, cmd.density, subpixel};
      const Atlas::Slot* slot = atlas.find(key);
      if (slot == nullptr) {
        const ui::GlyphBitmap& bitmap =
            ui::glyph_bitmap(cmd.style, glyph.index, cmd.density, cmd.density, subpixel);
        slot = atlas.add(key,
                         {.left = bitmap.left,
                          .top = bitmap.top,
                          .width = bitmap.width,
                          .height = bitmap.height},
                         [&](int x, int y) {
                           return bitmap.coverage[static_cast<std::size_t>(y) *
                                                      static_cast<std::size_t>(bitmap.width) +
                                                  static_cast<std::size_t>(x)];
                         });
      }
      if (slot == nullptr) {
        atlas_full = true;
        continue;
      }
      add_mask(*slot, whole_x + static_cast<float>(slot->left),
               base_y + static_cast<float>(slot->top), clip, cmd.color_rgba);
    }
  }

  // An icon's side, 0 if it cannot be drawn.
  static float icon_size(const ui::Rect& rect) {
    const float size = std::min(rect.w, rect.h);
    return is_finite(rect) && size > 0.0F ? size : 0.0F;
  }

  void build(const ui::DrawIconCmd& cmd, ImageUse* use) {
    const float size = icon_size(cmd.rect);
    const float left = std::round(cmd.rect.x + (cmd.rect.w - size) * 0.5F);
    const float top = std::round(cmd.rect.y + (cmd.rect.h - size) * 0.5F);
    const ui::Rect rect{left, top, size, size};
    if (!bounds_of(rect, cmd.clip_rect).has_value()) {
      return;
    }
    if (use != nullptr) {
      if (use->texture != nullptr) {
        const float texel = 1.0F / use->texture->width;
        add_image(*use->texture, *bounds_of(rect, cmd.clip_rect), rect, 0.0F,
                  {-left * texel, -top * texel, texel, texel}, 0.0F, cmd.tint_rgba.a);
      }
      return;
    }
    const Atlas::Key key{-1, static_cast<int>(cmd.icon), size, 0};
    const Atlas::Slot* slot = atlas.find(key);
    if (slot == nullptr) {
      const ui::RgbaImage bitmap = ui::icon_bitmap(cmd.icon, size);
      slot = atlas.add(
          key, {.width = static_cast<int>(bitmap.width), .height = static_cast<int>(bitmap.height)},
          [&](int x, int y) {
            return bitmap
                .rgba[(static_cast<std::size_t>(y) * bitmap.width + static_cast<std::size_t>(x)) *
                          4U +
                      3U];
          });
    }
    if (slot == nullptr) {
      atlas_full = true;
      return;
    }
    add_mask(*slot, left, top, cmd.clip_rect, cmd.tint_rgba);
  }

  // params: kind, corner radius, mipmap level. uv: from a position to texture coordinates.
  void add_image(const Texture& texture, const std::array<float, 4>& bounds, const ui::Rect& rect,
                 float radius, const std::array<float, 4>& uv, float level, std::uint8_t alpha) {
    add({.bounds = bounds,
         .shape = center_and_half_size(rect),
         .params = {number(Kind::Image), corner_radius(rect, radius), level},
         .uv = uv,
         .fill = {255, 255, 255, alpha}},
        texture.id);
  }

  void build(const ui::DrawImageCmd& cmd, ImageUse* use) {
    if (use == nullptr || use->texture == nullptr) {
      build(ui::DrawRectCmd{.rect = cmd.rect,
                            .clip_rect = cmd.clip_rect,
                            .fill_rgba = cmd.placeholder_rgba,
                            .border_rgba = {0, 0, 0, 0},
                            .corner_radius = cmd.corner_radius},
            nullptr);
      return;
    }
    const auto bounds = bounds_of(cmd.rect, cmd.clip_rect);
    if (!bounds.has_value()) {
      return;
    }
    const Texture& texture = *use->texture;
    // Texels per pixel: the picture fills the rectangle and is cropped around its center.
    const float step = std::min(texture.width / cmd.rect.w, texture.height / cmd.rect.h);
    const float center_x = cmd.rect.x + cmd.rect.w * 0.5F;
    const float center_y = cmd.rect.y + cmd.rect.h * 0.5F;
    const float u = step / texture.width;
    const float v = step / texture.height;
    const float opacity = std::clamp(cmd.opacity, 0.0F, 1.0F);
    add_image(texture, *bounds, cmd.rect, cmd.corner_radius,
              {0.5F - center_x * u, 0.5F - center_y * v, u, v},
              step > 1.0F ? std::log2(step) : 0.0F,
              static_cast<std::uint8_t>(std::lround(255.0F * opacity)));
  }

  // params: kind, start angle, animation tag. The vertex shader works out the rest from the tag's
  // current value, so a moving ring changes one uniform and no geometry.
  void build(const ui::DrawArcCmd& cmd, ImageUse* /*use*/) {
    const float half_stroke = cmd.stroke_width * 0.5F;
    if (!(cmd.radius > 0.0F) || !(half_stroke > 0.0F) || !std::isfinite(cmd.start_angle)) {
      return;
    }
    const float extent = cmd.radius + half_stroke;
    const ui::Rect rect{cmd.center_x - extent, cmd.center_y - extent, 2.0F * extent, 2.0F * extent};
    if (const auto bounds = bounds_of(rect, cmd.clip_rect)) {
      add({.bounds = *bounds,
           .shape = {cmd.center_x, cmd.center_y, cmd.radius, half_stroke},
           .params = {number(Kind::Arc), cmd.start_angle, static_cast<float>(cmd.sweep)},
           .fill = cmd.color_rgba});
    }
  }

  void build_all() {
    instances.clear();
    batches.clear();
    atlas_full = false;
    std::size_t next_use = 0;
    for (const ui::DrawCmd& command : list.commands) {
      ImageUse* use = texture_key(command).has_value() ? &uses[next_use++] : nullptr;
      surface = ui::surface_of(command);
      std::visit([&](const auto& cmd) { build(cmd, use); }, command);
    }
  }

  void rebuild() {
    const bool started_empty = atlas.empty();
    build_all();
    if (atlas_full && !started_empty) {
      // Starts over with only what this list needs. What still does not fit is left out.
      atlas.clear();
      build_all();
    }
    if (atlas_full) {
      ++stats.atlas_overflows;
      std::cerr << "spectrae: overlay glyph atlas (" << Atlas::kWidth << 'x' << Atlas::kHeight
                << ") is full; some glyphs or icons were dropped\n";
    }
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, atlas_texture);
    stats.texture_uploads += atlas.upload() ? 1U : 0U;
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(instances.size() * sizeof(Instance)),
                 instances.data(), GL_DYNAMIC_DRAW);
    ++stats.layouts;
    stale = false;
  }

  // The texture a command needs, if it is one of those that need their own.
  static std::optional<TextureKey> texture_key(const ui::DrawCmd& command) {
    if (const auto* image = std::get_if<ui::DrawImageCmd>(&command)) {
      return TextureKey{image->key, 0.0F};
    }
    const auto* icon = std::get_if<ui::DrawIconCmd>(&command);
    if (icon != nullptr && icon->icon == ui::IconId::Logo && icon_size(icon->rect) > 0.0F) {
      return TextureKey{"", icon_size(icon->rect)};
    }
    return std::nullopt;
  }

  // Points the attributes at a batch: GLES 3.0 has no base instance.
  void set_attributes(std::size_t first) const {
    const std::size_t base = first * sizeof(Instance);
    const auto attribute = [base](GLuint index, GLenum type, GLboolean normalized,
                                  std::size_t offset) {
      glVertexAttribPointer(index, 4, type, normalized, static_cast<GLsizei>(sizeof(Instance)),
                            reinterpret_cast<const void*>(base + offset));
    };
    attribute(0, GL_FLOAT, GL_FALSE, offsetof(Instance, bounds));
    attribute(1, GL_FLOAT, GL_FALSE, offsetof(Instance, shape));
    attribute(2, GL_FLOAT, GL_FALSE, offsetof(Instance, params));
    attribute(3, GL_FLOAT, GL_FALSE, offsetof(Instance, uv));
    attribute(4, GL_UNSIGNED_BYTE, GL_TRUE, offsetof(Instance, fill));
    attribute(5, GL_UNSIGNED_BYTE, GL_TRUE, offsetof(Instance, border));
  }
};

GlOverlayRenderer::GlOverlayRenderer(ui::IImageProvider* images, const ui::UiTheme& theme)
    : impl_(std::make_unique<Impl>()) {
  Impl& r = *impl_;
  r.images = images;
  r.theme = theme;
  {
    const std::string vertex_shader =
        std::format("#define SURFACE_COUNT {}\n", ui::kSurfaceCount) + kVertexShader;
    const ScopedShader vs(compile(GL_VERTEX_SHADER, vertex_shader.c_str()));
    const ScopedShader fs(compile(GL_FRAGMENT_SHADER, kFragmentShader));
    r.program = glCreateProgram();
    glAttachShader(r.program, vs.id);
    glAttachShader(r.program, fs.id);
    glLinkProgram(r.program);
  }
  GLint linked = GL_FALSE;
  glGetProgramiv(r.program, GL_LINK_STATUS, &linked);
  if (linked != GL_TRUE) {
    throw std::runtime_error("overlay program failed to link");
  }
  r.size_location = glGetUniformLocation(r.program, "u_size");
  r.animation_location = glGetUniformLocation(r.program, "u_animation");
  r.reveals_location = glGetUniformLocation(r.program, "u_reveals");
  glUseProgram(r.program);
  glUniform1i(glGetUniformLocation(r.program, "u_atlas"), 0);
  glUniform1i(glGetUniformLocation(r.program, "u_image"), 1);
  glUseProgram(0);

  glGetIntegerv(GL_MAX_TEXTURE_SIZE, &r.max_texture_size);
  glActiveTexture(GL_TEXTURE0);
  r.atlas_texture = make_texture(GL_NEAREST, GL_NEAREST);
  set_unpack_state(4);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, Atlas::kWidth, Atlas::kHeight, 0, GL_RED, GL_UNSIGNED_BYTE,
               nullptr);
  glBindTexture(GL_TEXTURE_2D, 0);

  glGenBuffers(1, &r.buffer);
  glGenVertexArrays(1, &r.vertex_array);
  glBindVertexArray(r.vertex_array);
  for (GLuint i = 0; i < 6U; ++i) {
    glEnableVertexAttribArray(i);
    glVertexAttribDivisor(i, 1);
  }
  glBindVertexArray(0);
  check_gl("GlOverlayRenderer setup");
}

GlOverlayRenderer::~GlOverlayRenderer() = default;

const GlOverlayRenderer::Stats& GlOverlayRenderer::stats() const {
  return impl_->stats;
}

void GlOverlayRenderer::set_frame(const Target& target, std::uint64_t revision) {
  impl_->target = target;
  impl_->revision = revision;
}

void GlOverlayRenderer::render_overlay(const ui::UiState& state, const ui::Viewport& viewport,
                                       ui::InputMode mode) {
  if (!state.has_content()) {
    return;
  }
  std::tuple key{impl_->revision, viewport, mode};
  if (impl_->layout_key != key) {
    set_draw_list(ui::compute_layout(state, viewport, mode, impl_->theme).draw_list);
    impl_->layout_key = std::move(key);
  }
  draw(ui::animation_values(state));
}

void GlOverlayRenderer::set_draw_list(ui::DrawList list) {
  Impl& r = *impl_;
  r.layout_key.reset();
  r.list = std::move(list);
  r.uses.clear();
  for (const ui::DrawCmd& command : r.list.commands) {
    if (auto key = Impl::texture_key(command)) {
      r.uses.push_back({.key = std::move(*key)});
    }
  }
  r.stale = true;
}

void GlOverlayRenderer::draw(const ui::AnimationValues& animation) {
  Impl& r = *impl_;
  if (r.list.commands.empty() || r.list.width == 0 || r.list.height == 0) {
    return;
  }
  ++r.frame;
  glActiveTexture(GL_TEXTURE1);
  r.refresh_images();
  if (r.stale) {
    r.rebuild();
  }

  if (!r.batches.empty()) {
    glBindFramebuffer(GL_FRAMEBUFFER, r.target.framebuffer);
    glViewport(0, 0, static_cast<GLsizei>(r.target.width), static_cast<GLsizei>(r.target.height));
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_CULL_FACE);
    // Colors are premultiplied. Destination alpha is kept as is, so an alpha swapchain (Android)
    // never turns translucent under the overlay.
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
    glUseProgram(r.program);
    glUniform2f(r.size_location, static_cast<float>(r.list.width),
                static_cast<float>(r.list.height));
    glUniform1f(r.animation_location,
                ui::animation_value(ui::AnimationTag::ChangeProgress, animation));
    std::array<GLfloat, 2U * ui::kSurfaceCount> reveals{};
    for (std::size_t i = 0; i < ui::kSurfaceCount; ++i) {
      const ui::Reveal reveal =
          ui::reveal_of(static_cast<ui::Surface>(i), animation.reveals, r.list.slide_distance);
      reveals[2U * i] = reveal.opacity;
      reveals[2U * i + 1U] = reveal.offset;
    }
    glUniform2fv(r.reveals_location, static_cast<GLsizei>(ui::kSurfaceCount), reveals.data());
    // projectM leaves sampler objects bound, and they would override the filters.
    glBindSampler(0, 0);
    glBindSampler(1, 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, r.atlas_texture);
    glActiveTexture(GL_TEXTURE1);
    glBindVertexArray(r.vertex_array);
    glBindBuffer(GL_ARRAY_BUFFER, r.buffer);
    for (const Impl::Batch& batch : r.batches) {
      glBindTexture(GL_TEXTURE_2D, batch.texture != 0U ? batch.texture : r.atlas_texture);
      r.set_attributes(batch.first);
      glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, static_cast<GLsizei>(batch.count));
      ++r.stats.draw_calls;
    }
    glBindVertexArray(0);
    glUseProgram(0);
    glDisable(GL_BLEND);
  }
  glBindBuffer(GL_ARRAY_BUFFER, 0);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, 0);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, 0);
  check_gl("GlOverlayRenderer::draw");
}

} // namespace spectrae::hosts::desktop
