#include "preset_preparer.hpp"

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <system_error>
#include <thread>
#include <utility>

#if defined(_WIN32)
#include <filesystem>
#else
#include <sys/stat.h>
#endif

namespace spectrae::adapters::engine_projectm {

struct PresetPreparer::ClientState {
  std::mutex mutex;
  std::uint64_t generation = 0;
  bool cancelled = false;
  bool active = false;
  std::string active_path;
  FileStamp active_stamp;
  std::string ready_path;
  FileStamp ready_stamp;
  PreparedPreset ready_preset;
  bool submitted = false;
};

class PresetPreparationWorker {
public:
  struct Request {
    std::weak_ptr<PresetPreparer::ClientState> client;
    std::uint64_t generation = 0;
    std::string path;
    FileStamp stamp;
    PrepareHooks hooks;
  };

  PresetPreparationWorker() = default;

  ~PresetPreparationWorker() {
    {
      std::scoped_lock lock(mutex_);
      stop_ = true;
      pending_.reset();
    }
    cv_.notify_one();
    if (thread_.joinable()) {
      thread_.join();
    }
  }

  PresetPreparationWorker(const PresetPreparationWorker&) = delete;
  PresetPreparationWorker& operator=(const PresetPreparationWorker&) = delete;

  // Queues `request`, replacing any unstarted pending request so background work stays bounded.
  // Returns false if the worker thread could not be started or is shutting down.
  bool submit(Request request) {
    std::optional<Request> replaced;
    {
      std::scoped_lock lock(mutex_);
      if (stop_) {
        return false;
      }
      if (!thread_.joinable()) {
        try {
          thread_ = std::thread([this] { run(); });
        } catch (const std::system_error&) {
          return false;
        }
      }
      replaced = std::move(pending_);
      pending_ = std::move(request);
    }
    cv_.notify_one();
    if (replaced) {
      clear_active(*replaced);
    }
    return true;
  }

  void cancel(const PresetPreparer::ClientState* client) {
    std::scoped_lock lock(mutex_);
    if (pending_) {
      if (auto pending_client = pending_->client.lock(); pending_client.get() == client) {
        pending_.reset();
      }
    }
  }

private:
  static void clear_active(const Request& req) {
    if (auto client = req.client.lock()) {
      std::scoped_lock lock(client->mutex);
      if (client->generation == req.generation) {
        client->active = false;
      }
    }
  }

  static void invoke_hook(const std::function<void(std::string_view)>& hook,
                          std::string_view path) {
    if (!hook) {
      return;
    }
    try {
      hook(path);
    } catch (...) {
    }
  }

  static void invoke_done(const std::function<void(std::string_view, bool)>& hook,
                          std::string_view path, bool ready) {
    if (!hook) {
      return;
    }
    try {
      hook(path, ready);
    } catch (...) {
    }
  }

  void run() {
    for (;;) {
      Request req;
      {
        std::unique_lock lock(mutex_);
        cv_.wait(lock, [this] { return stop_ || pending_.has_value(); });
        if (stop_) {
          return;
        }
        req = std::move(*pending_);
        pending_.reset();
      }

      if (!is_current(req)) {
        continue;
      }
      invoke_hook(req.hooks.on_start, req.path);

      bool stored = false;
      if (is_current(req)) {
        PreparedPreset result(projectm_prepare_preset_file(req.path.c_str()));
        if (result != nullptr && read_file_stamp(req.path) != req.stamp) {
          // The file changed while being read; discard the mismatched preparation.
          result.reset();
        }
        if (auto client = req.client.lock()) {
          std::scoped_lock lock(client->mutex);
          if (!client->cancelled && client->generation == req.generation) {
            client->active = false;
            if (result != nullptr) {
              client->ready_path = req.path;
              client->ready_stamp = req.stamp;
              client->ready_preset = std::move(result);
              client->submitted = false;
              stored = true;
            }
          }
        }
        // Any discarded result is freed here on the worker thread.
        result.reset();
      }
      invoke_done(req.hooks.on_done, req.path, stored);
    }
  }

  static bool is_current(const Request& req) {
    auto client = req.client.lock();
    if (!client) {
      return false;
    }
    std::scoped_lock lock(client->mutex);
    return !client->cancelled && client->generation == req.generation;
  }

  std::mutex mutex_;
  std::condition_variable cv_;
  std::optional<Request> pending_;
  bool stop_ = false;
  std::thread thread_;
};

namespace {

PresetPreparationWorker& shared_worker() {
  static PresetPreparationWorker worker;
  return worker;
}

} // namespace

FileStamp read_file_stamp(const std::string& path) {
  if (path.empty()) {
    return {};
  }
#if defined(_WIN32)
  std::error_code ec;
  const std::filesystem::path fs_path(path);
  if (!std::filesystem::is_regular_file(fs_path, ec) || ec) {
    return {};
  }
  const std::uintmax_t size = std::filesystem::file_size(fs_path, ec);
  if (ec) {
    return {};
  }
  const auto write_time = std::filesystem::last_write_time(fs_path, ec);
  if (ec) {
    return {};
  }
  const auto since_epoch = write_time.time_since_epoch();
  const auto secs = std::chrono::duration_cast<std::chrono::seconds>(since_epoch);
  FileStamp stamp;
  stamp.valid = true;
  stamp.size = static_cast<std::uint64_t>(size);
  stamp.mtime_sec = static_cast<std::int64_t>(secs.count());
  stamp.mtime_nsec =
      std::chrono::duration_cast<std::chrono::nanoseconds>(since_epoch - secs).count();
  return stamp;
#else
  struct stat st{};
  if (::stat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0) {
    return {};
  }
  FileStamp stamp;
  stamp.valid = true;
  stamp.size = static_cast<std::uint64_t>(st.st_size);
  stamp.mtime_sec = static_cast<std::int64_t>(st.st_mtim.tv_sec);
  stamp.mtime_nsec = static_cast<std::int64_t>(st.st_mtim.tv_nsec);
  stamp.ctime_sec = static_cast<std::int64_t>(st.st_ctim.tv_sec);
  stamp.ctime_nsec = static_cast<std::int64_t>(st.st_ctim.tv_nsec);
  stamp.dev = static_cast<std::uint64_t>(st.st_dev);
  stamp.ino = static_cast<std::uint64_t>(st.st_ino);
  return stamp;
#endif
}

PresetPreparer::PresetPreparer(PrepareHooks hooks)
    : worker_(shared_worker()), hooks_(std::move(hooks)), client_(std::make_shared<ClientState>()) {
}

PresetPreparer::~PresetPreparer() {
  {
    std::scoped_lock lock(client_->mutex);
    client_->cancelled = true;
    ++client_->generation;
    client_->active = false;
    client_->ready_preset.reset();
    client_->ready_path.clear();
    client_->ready_stamp = {};
  }
  worker_.cancel(client_.get());
}

void PresetPreparer::prepare(const std::string& path) {
  const FileStamp stamp = read_file_stamp(path);
  if (!stamp.valid) {
    {
      std::scoped_lock lock(client_->mutex);
      ++client_->generation;
      client_->active = false;
      client_->active_path.clear();
      client_->active_stamp = {};
      client_->ready_preset.reset();
      client_->ready_path.clear();
      client_->ready_stamp = {};
    }
    worker_.cancel(client_.get());
    return;
  }

  std::uint64_t generation = 0;
  {
    std::scoped_lock lock(client_->mutex);
    if (!client_->active && client_->ready_preset != nullptr && client_->ready_path == path &&
        client_->ready_stamp == stamp) {
      return;
    }
    if (client_->active && client_->active_path == path && client_->active_stamp == stamp) {
      return;
    }
    generation = ++client_->generation;
    client_->active = true;
    client_->active_path = path;
    client_->active_stamp = stamp;
    client_->ready_preset.reset();
    client_->ready_path.clear();
    client_->ready_stamp = {};
  }

  if (!worker_.submit({client_, generation, path, stamp, hooks_})) {
    std::scoped_lock lock(client_->mutex);
    if (client_->generation == generation) {
      client_->active = false;
    }
  }
}

unsigned int PresetPreparer::submit_shaders(projectm_handle handle) {
  std::unique_lock lock(client_->mutex, std::try_to_lock);
  if (!lock || !client_->ready_preset || client_->submitted) {
    return 0;
  }
  // The worker publishes once per generation. Only this render thread can start another
  // generation, take the published preset or destroy the client. Keep GL outside the lock.
  auto* ready = client_->ready_preset.get();
  client_->submitted = true;
  lock.unlock();
  return projectm_submit_prepared_shaders(handle, ready);
}

PreparedPreset PresetPreparer::take(const std::string& path) {
  const FileStamp current_stamp = read_file_stamp(path);
  std::scoped_lock lock(client_->mutex);
  if (client_->ready_preset != nullptr && client_->ready_path == path) {
    if (current_stamp.valid && client_->ready_stamp == current_stamp) {
      PreparedPreset preset = std::move(client_->ready_preset);
      client_->ready_path.clear();
      client_->ready_stamp = {};
      return preset;
    }
    // The file changed or disappeared since preparation; discard the stale result.
    client_->ready_preset.reset();
    client_->ready_path.clear();
    client_->ready_stamp = {};
  }
  return nullptr;
}

} // namespace spectrae::adapters::engine_projectm
