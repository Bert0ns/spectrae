#include "fd_io.hpp"

#include "run_apart.hpp"

#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

namespace spectrae::adapters::preset_manifest {
namespace {

std::optional<std::vector<std::uint8_t>> read_fd_bounded(int fd, std::size_t max_bytes,
                                                         const std::atomic<bool>& cancel,
                                                         std::string& error) {
  if (fd < 0) {
    error = "invalid file descriptor";
    return std::nullopt;
  }
  // poll() may call a file readable whose read() then blocks. Pipes and sockets heed this flag. A
  // file of a FUSE provider may not, and the kernel keeps it open until that read returns, even if
  // the descriptor is closed meanwhile.
  if (const int flags = ::fcntl(fd, F_GETFL); flags >= 0) {
    (void)::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
  }
  std::vector<std::uint8_t> bytes;
  std::array<std::uint8_t, 16384> chunk{};
  while (!cancel) {
    pollfd ready{.fd = fd, .events = POLLIN, .revents = 0};
    if (::poll(&ready, 1, static_cast<int>(kCancelCheck.count())) <= 0) {
      continue;
    }
    const ssize_t n = ::read(fd, chunk.data(), chunk.size());
    if (n < 0) {
      if (errno == EINTR) {
        continue;
      }
      if (errno == EAGAIN) { // Although poll() called it ready.
        std::this_thread::sleep_for(kCancelCheck);
        continue;
      }
      error = "read error";
      return std::nullopt;
    }
    if (n == 0) {
      return bytes;
    }
    if (bytes.size() + static_cast<std::size_t>(n) > max_bytes) {
      error = "exceeds size limit";
      return std::nullopt;
    }
    bytes.insert(bytes.end(), chunk.begin(), chunk.begin() + n);
  }
  error = "cancelled";
  return std::nullopt;
}

std::string write_fd(int fd, std::span<const std::uint8_t> bytes) {
  while (!bytes.empty()) {
    const ssize_t n = ::write(fd, bytes.data(), bytes.size());
    if (n >= 0) {
      bytes = bytes.subspan(static_cast<std::size_t>(n));
    } else if (errno != EINTR) {
      return "failed to write export ZIP";
    }
  }
  return {};
}

} // namespace

OwnedFd::~OwnedFd() {
  if (fd_ >= 0) {
    ::close(fd_);
  }
}

std::optional<FdContent> read_fd_apart(OwnedFd fd, std::size_t max_bytes,
                                       const std::atomic<bool>* cancel) {
  return run_apart(
      [fd = std::move(fd), max_bytes](const std::atomic<bool>& abandoned) mutable {
        const OwnedFd owned = std::move(fd);
        FdContent content;
        content.bytes = read_fd_bounded(owned.get(), max_bytes, abandoned, content.error);
        return content;
      },
      cancel, 4 * kCancelCheck);
}

std::optional<std::string> write_fd_apart(OwnedFd fd, std::vector<std::uint8_t> bytes,
                                          const std::atomic<bool>* closing) {
  constexpr auto kLongestQuitDelay = std::chrono::seconds(2);
  return run_apart(
      [fd = std::move(fd), bytes = std::move(bytes)](const std::atomic<bool>&) mutable {
        const OwnedFd owned = std::move(fd);
        return write_fd(owned.get(), bytes);
      },
      closing, kLongestQuitDelay);
}

} // namespace spectrae::adapters::preset_manifest
