#include "core/wav.hpp"

#include "core/rng.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <fstream>
#include <iterator>
#include <numbers>
#include <string_view>

namespace spectrae::core {
namespace {

constexpr std::uint16_t kFormatPcm = 1;
constexpr std::uint16_t kFormatFloat = 3;
constexpr std::uint16_t kFormatExtensible = 0xFFFE;

std::uint32_t read_le(std::span<const std::byte> bytes, std::size_t offset, std::size_t width) {
  std::uint32_t value = 0;
  for (std::size_t i = 0; i < width; ++i) {
    value |= std::to_integer<std::uint32_t>(bytes[offset + i]) << (8 * i);
  }
  return value;
}

bool has_tag(std::span<const std::byte> bytes, std::size_t offset, std::string_view tag) {
  return std::equal(tag.begin(), tag.end(), bytes.begin() + static_cast<std::ptrdiff_t>(offset),
                    [](char c, std::byte b) { return static_cast<std::byte>(c) == b; });
}

void put_le(std::vector<std::byte>& out, std::uint32_t value, std::size_t width) {
  for (std::size_t i = 0; i < width; ++i) {
    out.push_back(static_cast<std::byte>((value >> (8 * i)) & 0xFFU));
  }
}

void put_tag(std::vector<std::byte>& out, std::string_view tag) {
  for (const char c : tag) {
    out.push_back(static_cast<std::byte>(c));
  }
}

template <typename SampleFn> WavData fill(const SignalFormat& format, SampleFn sample_at) {
  WavData wav{format.sample_rate, format.channels, {}};
  const auto frames = static_cast<std::size_t>(
      std::llround(format.duration_seconds * static_cast<double>(format.sample_rate)));
  wav.samples.reserve(frames * format.channels);
  for (std::size_t i = 0; i < frames; ++i) {
    const float value = sample_at(i);
    wav.samples.insert(wav.samples.end(), format.channels, value);
  }
  return wav;
}

} // namespace

std::optional<WavData> parse_wav_bytes(std::span<const std::byte> bytes) {
  if (bytes.size() < 12 || !has_tag(bytes, 0, "RIFF") || !has_tag(bytes, 8, "WAVE")) {
    return std::nullopt;
  }

  std::uint16_t format_tag = 0;
  std::uint32_t channels = 0;
  std::uint32_t sample_rate = 0;
  std::uint32_t bits = 0;
  std::span<const std::byte> data;
  bool has_fmt = false;
  bool has_data = false;

  std::size_t offset = 12;
  while (offset + 8 <= bytes.size()) {
    const std::size_t body = offset + 8;
    const std::size_t size =
        std::min<std::size_t>(read_le(bytes, offset + 4, 4), bytes.size() - body);
    if (has_tag(bytes, offset, "fmt ") && size >= 16) {
      format_tag = static_cast<std::uint16_t>(read_le(bytes, body, 2));
      channels = read_le(bytes, body + 2, 2);
      sample_rate = read_le(bytes, body + 4, 4);
      bits = read_le(bytes, body + 14, 2);
      if (format_tag == kFormatExtensible && size >= 26) {
        format_tag = static_cast<std::uint16_t>(read_le(bytes, body + 24, 2)); // SubFormat GUID.
      }
      has_fmt = true;
    } else if (has_tag(bytes, offset, "data")) {
      data = bytes.subspan(body, size);
      has_data = true;
    }
    offset = body + size + (size & 1U);
  }

  const bool pcm16 = format_tag == kFormatPcm && bits == 16;
  const bool float32 = format_tag == kFormatFloat && bits == 32;
  if (!has_fmt || !has_data || channels == 0 || sample_rate == 0 || !(pcm16 || float32)) {
    return std::nullopt;
  }

  const std::size_t width = bits / 8;
  const std::size_t count = data.size() / (width * channels) * channels;
  WavData wav{sample_rate, channels, {}};
  wav.samples.resize(count);
  for (std::size_t i = 0; i < count; ++i) {
    const std::uint32_t raw = read_le(data, i * width, width);
    wav.samples[i] = pcm16 ? static_cast<float>(static_cast<std::int16_t>(raw)) / 32768.0F
                           : std::bit_cast<float>(raw);
  }
  return wav;
}

std::optional<WavData> read_wav_file(const std::filesystem::path& path) {
  std::ifstream file(path, std::ios::binary);
  if (!file) {
    return std::nullopt;
  }
  std::vector<char> chars{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
  return parse_wav_bytes(std::as_bytes(std::span<const char>(chars)));
}

std::vector<std::byte> encode_wav(const WavData& wav, WavSampleFormat format) {
  const bool pcm16 = format == WavSampleFormat::Pcm16;
  const std::uint32_t width = pcm16 ? 2 : 4;
  const auto data_size = static_cast<std::uint32_t>(wav.samples.size() * width);

  std::vector<std::byte> out;
  out.reserve(44 + data_size);
  put_tag(out, "RIFF");
  put_le(out, 36 + data_size, 4);
  put_tag(out, "WAVE");
  put_tag(out, "fmt ");
  put_le(out, 16, 4);
  put_le(out, pcm16 ? kFormatPcm : kFormatFloat, 2);
  put_le(out, wav.channels, 2);
  put_le(out, wav.sample_rate, 4);
  put_le(out, wav.sample_rate * wav.channels * width, 4);
  put_le(out, wav.channels * width, 2);
  put_le(out, width * 8, 2);
  put_tag(out, "data");
  put_le(out, data_size, 4);
  for (const float sample : wav.samples) {
    if (pcm16) {
      const float clamped = std::isfinite(sample) ? std::clamp(sample, -1.0F, 1.0F) : 0.0F;
      const auto value = static_cast<std::int16_t>(std::lround(clamped * 32767.0F));
      put_le(out, static_cast<std::uint16_t>(value), 2);
    } else {
      put_le(out, std::bit_cast<std::uint32_t>(sample), 4);
    }
  }
  return out;
}

WavData generate_silence(const SignalFormat& format) {
  return fill(format, [](std::size_t) { return 0.0F; });
}

WavData generate_sine(const SignalFormat& format, double frequency_hz, float amplitude) {
  const double step =
      2.0 * std::numbers::pi * frequency_hz / static_cast<double>(format.sample_rate);
  return fill(format, [&](std::size_t i) {
    return amplitude * static_cast<float>(std::sin(step * static_cast<double>(i)));
  });
}

WavData generate_click_track(const SignalFormat& format, double bpm, float amplitude) {
  const double rate = static_cast<double>(format.sample_rate);
  const double beat_samples = 60.0 / bpm * rate;
  const auto click_samples = static_cast<std::size_t>(0.010 * rate);
  return fill(format, [&](std::size_t i) {
    const auto beat = std::floor(static_cast<double>(i) / beat_samples);
    const auto beat_start = static_cast<std::size_t>(std::llround(beat * beat_samples));
    const std::size_t offset = i >= beat_start ? i - beat_start : 0;
    if (offset >= click_samples) {
      return 0.0F;
    }
    const double t = static_cast<double>(offset) / rate;
    return amplitude *
           static_cast<float>(std::exp(-t / 0.002) * std::sin(2.0 * std::numbers::pi * 1000.0 * t));
  });
}

WavData generate_bass_drop(const SignalFormat& format, float amplitude) {
  const double rate = static_cast<double>(format.sample_rate);
  const double drop_at = format.duration_seconds * rate / 2.0;
  return fill(format, [&](std::size_t i) {
    const auto n = static_cast<double>(i);
    if (n < drop_at) {
      return 0.0F;
    }
    return amplitude *
           static_cast<float>(std::sin(2.0 * std::numbers::pi * 50.0 * (n - drop_at) / rate));
  });
}

WavData generate_pink_noise(const SignalFormat& format, std::uint64_t seed, float amplitude) {
  SplitMix64 rng(seed);
  float b0 = 0.0F;
  float b1 = 0.0F;
  float b2 = 0.0F;
  WavData wav = fill(format, [&](std::size_t) {
    const float white = rng.next_unit_float() * 2.0F - 1.0F;
    b0 = 0.99765F * b0 + white * 0.0990460F;
    b1 = 0.96300F * b1 + white * 0.2965164F;
    b2 = 0.57000F * b2 + white * 1.0526913F;
    return b0 + b1 + b2 + white * 0.1848F;
  });
  float peak = 0.0F;
  for (const float sample : wav.samples) {
    peak = std::max(peak, std::abs(sample));
  }
  if (peak > 0.0F) {
    for (float& sample : wav.samples) {
      sample *= amplitude / peak;
    }
  }
  return wav;
}

WavData generate_sweep(const SignalFormat& format, double start_hz, double end_hz,
                       float amplitude) {
  const double rate = static_cast<double>(format.sample_rate);
  const double total = format.duration_seconds * rate;
  double phase = 0.0;
  return fill(format, [&](std::size_t i) {
    const float value = amplitude * static_cast<float>(std::sin(phase));
    const double hz = start_hz * std::pow(end_hz / start_hz, static_cast<double>(i) / total);
    phase = std::fmod(phase + 2.0 * std::numbers::pi * hz / rate, 2.0 * std::numbers::pi);
    return value;
  });
}

} // namespace spectrae::core
