#pragma once

#include <cstddef>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace spectrae::hosts::android {

using AssetReader = std::function<std::optional<std::string>(std::string_view asset_path)>;

struct PackExtractResult {
  bool ok = false;
  bool extracted = false;
  std::string version;
  std::filesystem::path pack_dir;
  std::filesystem::path manifest_path;
  std::filesystem::path textures_dir;
  std::size_t files_written = 0;
  std::string error;
};

// Extracts a version-stamped preset pack from bundled assets (under `asset_prefix`) into
// `<cache_root>/preset_pack`. Skips extraction when `.pack_version` already matches
// `<asset_prefix>/pack_version.txt` and `manifest.json` is present. On version change, stages the
// new pack and swaps it into place so stale files from older versions are removed.
[[nodiscard]] PackExtractResult extract_preset_pack(const std::filesystem::path& cache_root,
                                                    std::string_view asset_prefix,
                                                    const AssetReader& read_asset);

} // namespace spectrae::hosts::android
