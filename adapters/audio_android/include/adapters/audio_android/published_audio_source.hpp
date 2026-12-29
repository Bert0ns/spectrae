#pragma once

#include <memory>
#include <mutex>

namespace spectrae::adapters::audio_android {

class AndroidAudioSource;

// Hands the capture source to the render thread, which co-owns it while it uses it: withdrawing the
// source at any moment is safe. Any thread may call any method. The lock covers only a pointer copy
// or swap, and the capture threads never take it, because they push through their own handle.
// (std::atomic<std::shared_ptr> would do, but the NDK's libc++ does not have it.)
class PublishedAudioSource {
public:
  // Replaces the published source.
  void publish(std::shared_ptr<AndroidAudioSource> source);
  // Does nothing when another source has replaced `source`.
  void withdraw(const AndroidAudioSource* source);
  // Null while nothing is published. Keep the result only for the current frame.
  [[nodiscard]] std::shared_ptr<AndroidAudioSource> get() const;

private:
  mutable std::mutex mutex_;
  std::shared_ptr<AndroidAudioSource> source_;
};

// The slot that the JNI bridge fills and the Android host reads.
PublishedAudioSource& published_audio_source();

} // namespace spectrae::adapters::audio_android
