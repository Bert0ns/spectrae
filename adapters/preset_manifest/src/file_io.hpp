#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace spectrae::adapters::preset_manifest {

// Writes a temporary file beside `target` and renames it, creating the folder if needed.
[[nodiscard]] bool write_file_atomic(const std::filesystem::path& target,
                                     std::span<const std::uint8_t> bytes);

// Reads a regular file of at most `max_bytes`, and no symlink. On failure `error` says why.
[[nodiscard]] std::optional<std::vector<std::uint8_t>>
read_file_bounded(const std::filesystem::path& path, std::size_t max_bytes, std::string& error);

} // namespace spectrae::adapters::preset_manifest
