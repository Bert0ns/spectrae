#include "adapters/audio_android/published_audio_source.hpp"

#include <utility>

namespace spectrae::adapters::audio_android {

void PublishedAudioSource::publish(std::shared_ptr<AndroidAudioSource> source) {
  // The replaced source goes with the parameter, after the lock is released.
  std::lock_guard<std::mutex> lock(mutex_);
  source_.swap(source);
}

void PublishedAudioSource::withdraw(const AndroidAudioSource* source) {
  std::shared_ptr<AndroidAudioSource> withdrawn; // Freed after the lock is released.
  std::lock_guard<std::mutex> lock(mutex_);
  if (source_.get() == source) {
    withdrawn = std::move(source_);
  }
}

std::shared_ptr<AndroidAudioSource> PublishedAudioSource::get() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return source_;
}

PublishedAudioSource& published_audio_source() {
  static PublishedAudioSource slot;
  return slot;
}

} // namespace spectrae::adapters::audio_android
