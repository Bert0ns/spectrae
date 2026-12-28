#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace spectrae::core {

// The custom textures that the shaders of a MilkDrop preset sample (`sampler_clouds`,
// `sampler_fw_clouds`): their names in lowercase, sorted, each once, without the `fw_`, `fc_`,
// `pw_`, or `pc_` prefix. Leaves out the engine's own textures, such as `sampler_main`. Follows the
// rules of `tools/pack/build_pack.py`.
[[nodiscard]] std::vector<std::string> extract_texture_references(std::string_view milk_text);

} // namespace spectrae::core
