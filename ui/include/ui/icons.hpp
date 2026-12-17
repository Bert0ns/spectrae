#pragma once

#include "ui/draw_list.hpp"
#include "ui/i_image_provider.hpp"

namespace spectrae::ui {

// `icon` drawn `size_px` pixels wide and high, with straight alpha. UI icons are white, so their
// alpha is the coverage to tint. Empty for a size that is not positive or too large to be real.
[[nodiscard]] RgbaImage icon_bitmap(IconId icon, float size_px);

} // namespace spectrae::ui
