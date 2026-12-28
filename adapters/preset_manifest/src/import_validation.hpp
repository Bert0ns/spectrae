#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace spectrae::adapters::preset_manifest {

[[nodiscard]] std::string to_lower_ascii(std::string_view text);

// `ext` has its leading dot, in any case.
[[nodiscard]] bool is_milk_extension(std::string_view ext);
[[nodiscard]] bool is_zip_extension(std::string_view ext);

// Validates a ZIP entry path as hostile input. Returns normalized forward-slash path or nullopt.
[[nodiscard]] std::optional<std::string> validate_entry_path(std::string_view raw,
                                                             std::size_t max_len);

// True for the files macOS adds to archives. `normalized` comes from validate_entry_path().
[[nodiscard]] bool is_macos_metadata_path(std::string_view normalized);

// True if a path read from a manifest cannot leave the manifest's folder.
[[nodiscard]] bool is_safe_relative_manifest_path(const std::filesystem::path& rel);

// True if `bytes` can be the text of a preset.
[[nodiscard]] bool is_valid_milk_content(std::span<const std::uint8_t> bytes);

} // namespace spectrae::adapters::preset_manifest
