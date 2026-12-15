#pragma once

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace spectrae::core {

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4324) // Padding from alignas is intentional.
#endif

// Lock-free single-producer single-consumer ring buffer for interleaved float PCM.
//
// The audio capture thread is the only caller of push(); the render thread is the only caller of
// pop(). Neither side ever blocks: a full buffer drops the excess samples and counts them.
// Indices grow monotonically and wrap through the power-of-two mask, so every slot is usable.
class AudioRingBuffer {
public:
  // Capacity is rounded up to the next power of two.
  explicit AudioRingBuffer(std::size_t min_capacity)
      : buffer_(std::bit_ceil(std::max<std::size_t>(min_capacity, 1))), mask_(buffer_.size() - 1) {}

  AudioRingBuffer(const AudioRingBuffer&) = delete;
  AudioRingBuffer& operator=(const AudioRingBuffer&) = delete;

  // Producer only. Returns how many samples were written; the rest count as dropped.
  std::size_t push(std::span<const float> samples) {
    const std::size_t head = head_.load(std::memory_order_relaxed);
    const std::size_t tail = tail_.load(std::memory_order_acquire);
    const std::size_t count = std::min(samples.size(), capacity() - (head - tail));
    copy_in(head, samples.first(count));
    head_.store(head + count, std::memory_order_release);
    if (count < samples.size()) {
      dropped_.fetch_add(samples.size() - count, std::memory_order_relaxed);
    }
    return count;
  }

  // Consumer only. Returns how many samples were read into `out`.
  std::size_t pop(std::span<float> out) {
    const std::size_t tail = tail_.load(std::memory_order_relaxed);
    const std::size_t head = head_.load(std::memory_order_acquire);
    const std::size_t count = std::min(out.size(), head - tail);
    copy_out(tail, out.first(count));
    tail_.store(tail + count, std::memory_order_release);
    return count;
  }

  // Samples ready to pop. Exact when called from the consumer thread; a lower bound when called
  // from the producer thread. Call from the producer or consumer thread only.
  [[nodiscard]] std::size_t available_read() const {
    const std::size_t tail = tail_.load(std::memory_order_acquire);
    const std::size_t head = head_.load(std::memory_order_acquire);
    return head - tail;
  }

  // Free slots for push. Exact when called from the producer thread; a lower bound when called
  // from the consumer thread. Call from the producer or consumer thread only.
  [[nodiscard]] std::size_t available_write() const {
    const std::size_t used = available_read();
    return used >= capacity() ? 0 : capacity() - used;
  }

  [[nodiscard]] std::size_t capacity() const {
    return buffer_.size();
  }

  [[nodiscard]] std::uint64_t dropped_samples() const {
    return dropped_.load(std::memory_order_relaxed);
  }

  // Not thread-safe: call only while neither producer nor consumer is active.
  void reset() {
    head_.store(0, std::memory_order_relaxed);
    tail_.store(0, std::memory_order_relaxed);
    dropped_.store(0, std::memory_order_relaxed);
  }

private:
  void copy_in(std::size_t index, std::span<const float> samples) {
    const std::size_t start = index & mask_;
    const std::size_t first = std::min(samples.size(), capacity() - start);
    std::copy_n(samples.begin(), first, buffer_.begin() + static_cast<std::ptrdiff_t>(start));
    std::copy(samples.begin() + static_cast<std::ptrdiff_t>(first), samples.end(), buffer_.begin());
  }

  void copy_out(std::size_t index, std::span<float> out) const {
    const std::size_t start = index & mask_;
    const std::size_t first = std::min(out.size(), capacity() - start);
    const auto begin = buffer_.begin() + static_cast<std::ptrdiff_t>(start);
    std::copy_n(begin, first, out.begin());
    std::copy_n(buffer_.begin(), out.size() - first,
                out.begin() + static_cast<std::ptrdiff_t>(first));
  }

  std::vector<float> buffer_;
  std::size_t mask_;
  alignas(64) std::atomic<std::size_t> head_{0}; // Written by the producer.
  alignas(64) std::atomic<std::size_t> tail_{0}; // Written by the consumer.
  alignas(64) std::atomic<std::uint64_t> dropped_{0};
};

#ifdef _MSC_VER
#pragma warning(pop)
#endif

} // namespace spectrae::core
