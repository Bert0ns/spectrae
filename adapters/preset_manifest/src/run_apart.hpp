#pragma once

#include "cancellation.hpp"

#include <atomic>
#include <chrono>
#include <exception>
#include <future>
#include <memory>
#include <optional>
#include <thread>
#include <type_traits>
#include <utility>

namespace spectrae::adapters::preset_manifest {

// How often a wait looks at its cancel flag.
inline constexpr auto kCancelCheck = std::chrono::milliseconds(50);

// Runs `work(abandoned)` on a thread of its own and waits for it. A document provider can block a
// write for as long as it likes, and a read of a file that ignores O_NONBLOCK. So once `cancel` is
// set, this waits only `grace` longer, then returns nothing and leaves the thread to end by itself.
//
// That thread may outlive the caller, and everything the caller owns. So `work` must own all it
// uses, such as the descriptor and the bytes, and capture no reference or borrowed pointer. The
// thread and this call share the flag and the promise, and whoever ends last frees them.
// `abandoned` tells `work` that nobody waits for its result any more. An exception from `work`
// reaches the caller, or is dropped if it was abandoned.
template <typename Work>
auto run_apart(Work work, const std::atomic<bool>* cancel, std::chrono::milliseconds grace)
    -> std::optional<std::invoke_result_t<Work&, const std::atomic<bool>&>> {
  struct State {
    std::promise<std::invoke_result_t<Work&, const std::atomic<bool>&>> promise;
    std::atomic<bool> abandoned{false};
  };
  const auto state = std::make_shared<State>();
  auto future = state->promise.get_future();
  std::thread([state, work = std::move(work)]() mutable {
    try {
      state->promise.set_value(work(state->abandoned));
    } catch (...) {
      state->promise.set_exception(std::current_exception());
    }
  }).detach();
  while (future.wait_for(kCancelCheck) != std::future_status::ready) {
    if (is_set(cancel)) {
      state->abandoned = true;
      if (future.wait_for(grace) != std::future_status::ready) {
        return std::nullopt;
      }
    }
  }
  return future.get();
}

} // namespace spectrae::adapters::preset_manifest
