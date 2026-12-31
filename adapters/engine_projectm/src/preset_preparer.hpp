#pragma once

#include <projectM-4/projectM.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

namespace spectrae::adapters::engine_projectm {

struct PreparedPresetDeleter {
  void operator()(projectm_prepared_preset* preset) const {
    projectm_destroy_prepared_preset(preset);
  }
};
using PreparedPreset = std::unique_ptr<projectm_prepared_preset, PreparedPresetDeleter>;

// Metadata snapshot used to confirm a path is a regular file and detect edits or replacements
// without reading the file contents on the render thread.
struct FileStamp {
  bool valid = false;
  std::uint64_t size = 0;
  std::int64_t mtime_sec = 0;
  std::int64_t mtime_nsec = 0;
  std::int64_t ctime_sec = 0;
  std::int64_t ctime_nsec = 0;
  std::uint64_t dev = 0;
  std::uint64_t ino = 0;

  bool operator==(const FileStamp&) const = default;
};

// Non-blocking regular-file check and version stamp. Returns invalid for missing files,
// directories, FIFOs, and other non-regular entries.
[[nodiscard]] FileStamp read_file_stamp(const std::string& path);

struct PrepareHooks {
  std::function<void(std::string_view path)> on_start;
  std::function<void(std::string_view path, bool ready)> on_done;
};

class PresetPreparationWorker;

// Reads one preset file ahead and translates its enabled shaders on a shared background worker
// whose lifetime is independent of any GL engine. Not thread-safe on the caller side: call from
// the render thread only, after at least one projectm_create() call has initialized libprojectM's
// static shaders. No method (including the destructor) waits for the worker thread.
class PresetPreparer {
public:
  explicit PresetPreparer(PrepareHooks hooks = {});
  ~PresetPreparer();
  PresetPreparer(const PresetPreparer&) = delete;
  PresetPreparer& operator=(const PresetPreparer&) = delete;

  // Hints that `path` is next. Coalesces unchanged hints (same path and file stamp), replaces
  // queued work for different paths or edited files, and clears queued/ready work when `path` is
  // empty or not a regular file.
  void prepare(const std::string& path);

  // Submit a ready translation once, with the GL context current.
  [[nodiscard]] unsigned int submit_shaders(projectm_handle handle);

  // Returns the prepared preset if it matches `path` and the file's current version stamp, or
  // null without waiting for the worker. Discards stale results if the file changed.
  [[nodiscard]] PreparedPreset take(const std::string& path);

private:
  friend class PresetPreparationWorker;
  struct ClientState;

  PresetPreparationWorker& worker_;
  PrepareHooks hooks_;
  std::shared_ptr<ClientState> client_;
};

} // namespace spectrae::adapters::engine_projectm
