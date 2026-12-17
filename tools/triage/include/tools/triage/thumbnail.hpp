#pragma once

#include "core/wav.hpp"

#include <cstdint>
#include <span>
#include <string_view>

// Pure helpers behind spectrae_thumbnails: which frame of a preset makes the best picture, and the
// music it is rendered to. No GL and no projectM, so they build and test on every platform.
namespace spectrae::tools::triage {

// Both are computed on Rec. 709 luma in [0, 1]; contrast is its standard deviation.
struct FrameStats {
  double mean_luminance = 0.0;
  double contrast = 0.0;
};

// `rgba` is tightly packed RGBA8; alpha is ignored. An empty frame gives zeros.
[[nodiscard]] FrameStats frame_stats(std::span<const std::uint8_t> rgba);

// Higher is better. The score is the contrast, reduced the further the mean luminance lies outside
// [0.1, 0.7], so a dark or blown-out frame wins only when no better one exists.
[[nodiscard]] double thumbnail_score(const FrameStats& stats);

// "almost black", "almost white", "almost flat", or empty for a usable picture.
[[nodiscard]] std::string_view thumbnail_warning(const FrameStats& stats);

// Deterministic music at 120 BPM: a kick on each beat, hats between them, and a bass line and
// chords that change every two seconds. The chords differ slightly between left and right so stereo
// waveforms open up. Samples stay in [-1, 1].
[[nodiscard]] core::WavData generate_thumbnail_music(const core::SignalFormat& format);

} // namespace spectrae::tools::triage
