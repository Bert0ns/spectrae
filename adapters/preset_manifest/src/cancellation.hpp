#pragma once

#include <atomic>

namespace spectrae::adapters::preset_manifest {

// A null `cancel` is never set.
[[nodiscard]] inline bool is_set(const std::atomic<bool>* cancel) {
  return cancel != nullptr && cancel->load(std::memory_order_relaxed);
}

} // namespace spectrae::adapters::preset_manifest
