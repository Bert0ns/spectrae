#include "core/wav.hpp"
#include "ports/i_audio_source.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <limits>
#include <optional>
#include <vector>

namespace spectrae {
namespace {

core::WavData sample_wav() {
  return {44100, 2, {0.0F, -1.0F, 0.5F, -0.5F, 0.25F, 1.0F, -0.125F, 0.75F}};
}

TEST_CASE("WAV float32 round-trips exactly", "[core][wav]") {
  const core::WavData original = sample_wav();
  const std::vector<std::byte> bytes = core::encode_wav(original, core::WavSampleFormat::Float32);
  REQUIRE(bytes.size() == 44 + original.samples.size() * 4);

  const std::optional<core::WavData> parsed = core::parse_wav_bytes(bytes);
  REQUIRE(parsed.has_value());
  REQUIRE(parsed->sample_rate == 44100);
  REQUIRE(parsed->channels == 2);
  REQUIRE(parsed->frame_count() == 4);
  REQUIRE(parsed->samples == original.samples);
}

TEST_CASE("WAV PCM16 round-trips within quantization error", "[core][wav]") {
  const core::WavData original = sample_wav();
  const std::vector<std::byte> bytes = core::encode_wav(original, core::WavSampleFormat::Pcm16);
  REQUIRE(bytes.size() == 44 + original.samples.size() * 2);

  const std::optional<core::WavData> parsed = core::parse_wav_bytes(bytes);
  REQUIRE(parsed.has_value());
  REQUIRE(parsed->samples.size() == original.samples.size());
  for (std::size_t i = 0; i < original.samples.size(); ++i) {
    REQUIRE(parsed->samples[i] == Catch::Approx(original.samples[i]).margin(1.0 / 16384.0));
  }
}

TEST_CASE("WAV parser reads hand-built PCM16 bytes with extra chunks", "[core][wav]") {
  // Mono 8 kHz, a 3-byte "LIST" chunk (padded to 4) before "data", samples 16384 and -32768.
  const std::vector<unsigned char> raw = {
      'R',  'I',  'F', 'F', 44, 0, 0,  0, 'W',  'A',  'V',  'E', //
      'f',  'm',  't', ' ', 16, 0, 0,  0, 1,    0,    1,    0,
      0x40, 0x1F, 0,   0,                                      // PCM, 1 ch, 8000 Hz
      0x80, 0x3E, 0,   0,   2,  0, 16, 0,                      // byte rate, align, bits
      'L',  'I',  'S', 'T', 3,  0, 0,  0, 'a',  'b',  'c',  0, //
      'd',  'a',  't', 'a', 4,  0, 0,  0, 0x00, 0x40, 0x00, 0x80};
  std::vector<std::byte> bytes(raw.size());
  std::transform(raw.begin(), raw.end(), bytes.begin(),
                 [](unsigned char c) { return static_cast<std::byte>(c); });

  const std::optional<core::WavData> parsed = core::parse_wav_bytes(bytes);
  REQUIRE(parsed.has_value());
  REQUIRE(parsed->sample_rate == 8000);
  REQUIRE(parsed->channels == 1);
  REQUIRE(parsed->samples == std::vector<float>{0.5F, -1.0F});
}

TEST_CASE("WAV parser rejects malformed and unsupported input", "[core][wav]") {
  REQUIRE_FALSE(core::parse_wav_bytes({}).has_value());

  std::vector<std::byte> bytes = core::encode_wav(sample_wav(), core::WavSampleFormat::Pcm16);
  std::vector<std::byte> bad_magic = bytes;
  bad_magic[0] = std::byte{'X'};
  REQUIRE_FALSE(core::parse_wav_bytes(bad_magic).has_value());

  std::vector<std::byte> pcm24 = bytes;
  pcm24[34] = std::byte{24}; // bits per sample
  REQUIRE_FALSE(core::parse_wav_bytes(pcm24).has_value());

  std::vector<std::byte> no_data(bytes.begin(), bytes.begin() + 36);
  REQUIRE_FALSE(core::parse_wav_bytes(no_data).has_value());

  REQUIRE_FALSE(core::read_wav_file("does/not/exist.wav").has_value());
}

TEST_CASE("Signal generators are deterministic and shaped as specified", "[core][wav]") {
  const core::SignalFormat format{48000, 2, 1.0};
  REQUIRE(core::generate_silence(format).samples == std::vector<float>(96000, 0.0F));

  const core::WavData sine = core::generate_sine(format, 1000.0, 0.5F);
  REQUIRE(sine.frame_count() == 48000);
  REQUIRE(sine.samples[0] == sine.samples[1]); // Both channels carry the same signal.
  REQUIRE(*std::max_element(sine.samples.begin(), sine.samples.end()) ==
          Catch::Approx(0.5F).margin(1e-4));

  const core::WavData clicks = core::generate_click_track({48000, 1, 2.0}, 120.0);
  // Clicks start every 24000 samples and decay to silence within 10 ms.
  REQUIRE(clicks.samples[24000 + 10] != 0.0F);
  REQUIRE(clicks.samples[24000 + 480] == 0.0F);
  REQUIRE(clicks.samples[12000] == 0.0F);

  const core::WavData drop = core::generate_bass_drop({48000, 1, 2.0});
  REQUIRE(std::all_of(drop.samples.begin(), drop.samples.begin() + 48000,
                      [](float s) { return s == 0.0F; }));
  REQUIRE(*std::max_element(drop.samples.begin(), drop.samples.end()) > 0.7F);

  const core::WavData pink = core::generate_pink_noise(format, 3, 0.5F);
  REQUIRE(pink.samples == core::generate_pink_noise(format, 3, 0.5F).samples);
  REQUIRE(pink.samples != core::generate_pink_noise(format, 4, 0.5F).samples);
  float peak = 0.0F;
  for (const float s : pink.samples) {
    peak = std::max(peak, std::abs(s));
  }
  REQUIRE(peak == Catch::Approx(0.5F));

  const core::WavData sweep = core::generate_sweep(format, 20.0, 20000.0);
  REQUIRE(sweep.frame_count() == 48000);
  REQUIRE(std::all_of(sweep.samples.begin(), sweep.samples.end(),
                      [](float s) { return std::abs(s) <= 0.5F; }));
}

TEST_CASE("WavFileSource streams a file in whole-frame chunks", "[ports][wav]") {
  const core::WavData original = core::generate_sine({48000, 2, 0.01}, 440.0); // 480 frames
  const std::filesystem::path path =
      std::filesystem::temp_directory_path() / "spectrae_test_wav_source.wav";
  {
    const std::vector<std::byte> bytes = core::encode_wav(original, core::WavSampleFormat::Float32);
    std::ofstream file(path, std::ios::binary);
    file.write(reinterpret_cast<const char*>(bytes.data()),
               static_cast<std::streamsize>(bytes.size()));
  }

  std::optional<ports::WavFileSource> source = ports::WavFileSource::open(path);
  std::filesystem::remove(path);
  REQUIRE(source.has_value());
  const ports::AudioSourceInfo info = source->info();
  REQUIRE(info.sample_rate == 48000);
  REQUIRE(info.channels == 2);
  REQUIRE(info.name == "spectrae_test_wav_source.wav");

  // 101 is odd, so each read must round down to 50 stereo frames.
  std::array<float, 101> chunk{};
  std::vector<float> streamed;
  while (!source->finished()) {
    const std::size_t count = source->read(chunk);
    REQUIRE(count % 2 == 0);
    REQUIRE(count > 0);
    streamed.insert(streamed.end(), chunk.begin(),
                    chunk.begin() + static_cast<std::ptrdiff_t>(count));
  }
  REQUIRE(streamed == original.samples);
  REQUIRE(source->read(chunk) == 0);

  source->rewind();
  REQUIRE(source->read(chunk) == 100);
  REQUIRE_FALSE(ports::WavFileSource::open("does/not/exist.wav").has_value());
}

TEST_CASE("WAV PCM16 encoding maps non-finite samples to silence", "[core][wav]") {
  const core::WavData wav{48000,
                          1,
                          {std::numeric_limits<float>::quiet_NaN(),
                           std::numeric_limits<float>::infinity(),
                           -std::numeric_limits<float>::infinity(), 0.5F}};
  const std::optional<core::WavData> decoded =
      core::parse_wav_bytes(core::encode_wav(wav, core::WavSampleFormat::Pcm16));
  REQUIRE(decoded.has_value());
  REQUIRE(decoded->samples.size() == 4);
  REQUIRE(decoded->samples[0] == 0.0F);
  REQUIRE(decoded->samples[1] == 0.0F);
  REQUIRE(decoded->samples[2] == 0.0F);
  REQUIRE(decoded->samples[3] == Catch::Approx(0.5).margin(0.001));
}

TEST_CASE("MemoryAudioSource finishes despite unaligned trailing samples", "[ports]") {
  ports::MemoryAudioSource source(core::WavData{48000, 2, {0.1F, 0.2F, 0.3F, 0.4F, 0.5F}});
  std::array<float, 8> chunk{};
  REQUIRE_FALSE(source.finished());
  REQUIRE(source.read(chunk) == 4);
  REQUIRE(source.finished()); // One stray sample is not a whole stereo frame.
  REQUIRE(source.read(chunk) == 0);
}

} // namespace
} // namespace spectrae
