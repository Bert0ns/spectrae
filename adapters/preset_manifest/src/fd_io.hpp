#pragma once

#include "adapters/preset_manifest/preset_import_export.hpp"

#if !defined(_WIN32)
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace spectrae::adapters::preset_manifest {

struct FdContent {
  std::optional<std::vector<std::uint8_t>> bytes;
  std::string error;
};

// Reads all of `fd`, at most `max_bytes`, and closes it. Nothing when cancelled. The file is closed
// by then, unless its read() ignores O_NONBLOCK.
[[nodiscard]] std::optional<FdContent> read_fd_apart(OwnedFd fd, std::size_t max_bytes,
                                                     const std::atomic<bool>* cancel);

// Writes `bytes` to `fd` and closes it. Returns the error, empty if there is none, or nothing if
// `closing` was set and the provider still did not take the data after 2 seconds: the writing goes
// on without the caller.
[[nodiscard]] std::optional<std::string> write_fd_apart(OwnedFd fd, std::vector<std::uint8_t> bytes,
                                                        const std::atomic<bool>* closing);

} // namespace spectrae::adapters::preset_manifest
#endif
