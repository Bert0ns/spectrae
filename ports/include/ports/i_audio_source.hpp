#pragma once

#include "core/wav.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <utility>

namespace spectrae::ports {

struct AudioSourceInfo {
  std::string name;
  std::uint32_t sample_rate = 48000;
  std::uint32_t channels = 2;
};

// Where captured audio comes from. Implementations must never block the caller.
class IAudioSource {
public:
  virtual ~IAudioSource() = default;

  [[nodiscard]] virtual AudioSourceInfo info() const = 0;

  // Copies up to out.size() interleaved samples, always a whole number of frames. Returns the
  // number of samples written; 0 means nothing is available right now.
  virtual std::size_t read(std::span<float> out) = 0;
};

// Plays a fixed buffer once, in caller-sized chunks. Used by deterministic tests and tools.
class MemoryAudioSource : public IAudioSource {
public:
  explicit MemoryAudioSource(core::WavData data, std::string name = "memory")
      : data_(std::move(data)), name_(std::move(name)) {}

  [[nodiscard]] AudioSourceInfo info() const override {
    return {name_, data_.sample_rate, data_.channels};
  }

  std::size_t read(std::span<float> out) override {
    const std::size_t channels = std::max<std::uint32_t>(data_.channels, 1);
    const std::size_t remaining = data_.samples.size() - position_;
    const std::size_t count = std::min(out.size(), remaining) / channels * channels;
    std::copy_n(data_.samples.begin() + static_cast<std::ptrdiff_t>(position_), count, out.begin());
    position_ += count;
    return count;
  }

  [[nodiscard]] bool finished() const {
    // Fewer than one whole frame left: unaligned trailing samples are never readable.
    return data_.samples.size() - position_ < std::max<std::uint32_t>(data_.channels, 1);
  }

  void rewind() {
    position_ = 0;
  }

private:
  core::WavData data_;
  std::string name_;
  std::size_t position_ = 0;
};

// A MemoryAudioSource loaded from a PCM16 or float32 WAV file.
class WavFileSource final : public MemoryAudioSource {
public:
  [[nodiscard]] static std::optional<WavFileSource> open(const std::filesystem::path& path) {
    std::optional<core::WavData> data = core::read_wav_file(path);
    if (!data) {
      return std::nullopt;
    }
    return WavFileSource(std::move(*data), path.filename().string());
  }

private:
  WavFileSource(core::WavData data, std::string name)
      : MemoryAudioSource(std::move(data), std::move(name)) {}
};

} // namespace spectrae::ports
