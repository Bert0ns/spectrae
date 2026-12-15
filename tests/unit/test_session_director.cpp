#include "app/session.hpp"
#include "core/wav.hpp"
#include "ports/i_audio_source.hpp"
#include "ports/i_clock.hpp"
#include "ports/i_frame_sink.hpp"
#include "ports/i_preset_repository.hpp"
#include "ports/i_rng.hpp"

#include "../contract/null_visualizer_engine.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace spectrae {
namespace {

class MemoryPresetRepository final : public ports::IPresetRepository {
public:
  explicit MemoryPresetRepository(std::vector<core::PresetMetadata> presets)
      : presets_(std::move(presets)) {}

  std::vector<core::PresetMetadata> list_presets() override {
    return presets_;
  }

  std::optional<std::string> read_preset_text(std::string_view id) override {
    for (const auto& preset : presets_) {
      if (preset.id == id) {
        return "preset_body:" + preset.id;
      }
    }
    return std::nullopt;
  }

  bool save_preference(std::string_view id, bool favorite, bool banned) override {
    saved_preferences_[std::string(id)] = {favorite, banned};
    return true;
  }

  std::map<std::string, std::pair<bool, bool>> saved_preferences_;

private:
  std::vector<core::PresetMetadata> presets_;
};

class RecordingFrameSink final : public ports::IFrameSink {
public:
  void consume(const core::FrameTime& time, const ports::FrameImage& image) override {
    ++frames_consumed;
    last_time = time;
    last_width = image.width;
    last_height = image.height;
  }

  std::uint64_t frames_consumed = 0;
  core::FrameTime last_time{};
  std::uint32_t last_width = 0;
  std::uint32_t last_height = 0;
};

core::WavData make_sine_wav(std::uint32_t sample_rate, std::uint32_t frames) {
  core::WavData wav;
  wav.sample_rate = sample_rate;
  wav.channels = 2U;
  wav.samples.resize(static_cast<std::size_t>(frames) * 2U);
  for (std::uint32_t i = 0; i < frames; ++i) {
    const float value = std::sin(2.0F * 3.14159265F * 440.0F * static_cast<float>(i) /
                                 static_cast<float>(sample_rate)) *
                        0.5F;
    wav.samples[static_cast<std::size_t>(i) * 2U] = value;
    wav.samples[static_cast<std::size_t>(i) * 2U + 1U] = value;
  }
  return wav;
}

std::vector<core::PresetMetadata> make_presets() {
  return {
      {"p1", "Preset 1", "p1.milk", core::PresetTier::TvSafe},
      {"p2", "Preset 2", "p2.milk", core::PresetTier::TvSafe},
      {"p3", "Preset 3", "p3.milk", core::PresetTier::DesktopOnly},
  };
}

TEST_CASE("Session lifecycle gates ticking and tracks stats deterministically", "[app][session]") {
  ports::FixedClock clock(0.5);
  ports::MemoryAudioSource audio(make_sine_wav(48000U, 48000U));
  contract::NullVisualizerEngine engine;
  MemoryPresetRepository repo(make_presets());
  RecordingFrameSink sink;
  ports::DeterministicRng rng(42);

  app::DirectorConfig cfg;
  cfg.scheduler.auto_advance_seconds = 2.0;
  cfg.scheduler.transition_seconds = 1.0;

  app::Session session(clock, &audio, &engine, &repo, &sink, &rng, cfg);
  const ports::RenderTarget target{0U, 1280U, 720U};

  // Ticking before start() is a no-op.
  REQUIRE_FALSE(session.is_running());
  REQUIRE_FALSE(session.tick(0.5, target));
  REQUIRE(engine.frames_rendered() == 0U);
  REQUIRE(sink.frames_consumed == 0U);

  REQUIRE(session.start());
  REQUIRE(session.is_running());

  // Tick at t=0.5 (first preset load), 1.0, 1.5, 2.0, 2.5 (auto-advance at delta >= 2.0s).
  for (int i = 0; i < 5; ++i) {
    REQUIRE(session.tick(0.5, target));
  }

  REQUIRE(engine.frames_rendered() == 5U);
  REQUIRE(sink.frames_consumed == 5U);
  REQUIRE(engine.loaded_presets().size() == 2U);
  REQUIRE(engine.loaded_presets()[0] != engine.loaded_presets()[1]);
  REQUIRE(engine.audio_samples_submitted() > 0U);
  REQUIRE(session.director().latest_spectrum().rms > 0.1F);

  const app::SessionStats stats = session.stats();
  REQUIRE(stats.frames_rendered == 5U);
  REQUIRE(stats.presets_loaded == 2U);
  REQUIRE(stats.audio_samples_consumed == engine.audio_samples_submitted());
  REQUIRE(stats.current_scale == Catch::Approx(1.00F));

  session.stop();
  REQUIRE_FALSE(session.is_running());
  REQUIRE_FALSE(session.tick(0.5, target));
  REQUIRE(engine.frames_rendered() == 5U);
}

TEST_CASE("Session produces identical output for identical seed and inputs", "[app][session]") {
  const auto run_once = []() {
    ports::FixedClock clock(1.0);
    ports::MemoryAudioSource audio(make_sine_wav(48000U, 24000U));
    contract::NullVisualizerEngine engine;
    MemoryPresetRepository repo(make_presets());
    ports::DeterministicRng rng(999);

    app::DirectorConfig cfg;
    cfg.scheduler.auto_advance_seconds = 3.0;
    app::Session session(clock, &audio, &engine, &repo, nullptr, &rng, cfg);
    session.start();
    for (int i = 0; i < 12; ++i) {
      session.tick(1.0, {0U, 1280U, 720U});
    }
    return engine.loaded_presets();
  };

  const auto first_run = run_once();
  const auto second_run = run_once();
  REQUIRE(first_run.size() >= 3U);
  REQUIRE(first_run == second_run);
}

TEST_CASE("Director persists favorites and bans and enforces lock mode", "[app][director]") {
  ports::FixedClock clock(1.0);
  contract::NullVisualizerEngine engine;
  MemoryPresetRepository repo(make_presets());
  ports::DeterministicRng rng(7);

  app::DirectorConfig cfg;
  cfg.scheduler.auto_advance_seconds = 2.0;
  app::Session session(clock, nullptr, &engine, &repo, nullptr, &rng, cfg);
  session.start();

  // First tick loads initial preset.
  session.tick(1.0, {0U, 1280U, 720U});
  const core::PresetMetadata* initial = session.director().current_preset();
  REQUIRE(initial != nullptr);
  const std::string initial_id = initial->id;

  // Toggle favorite persists to repository.
  REQUIRE(session.director().toggle_favorite());
  REQUIRE(session.director().current_preset()->favorite);
  REQUIRE(repo.saved_preferences_.at(initial_id) == std::make_pair(true, false));

  // Lock prevents auto-advance even after many seconds.
  REQUIRE(session.director().toggle_lock());
  REQUIRE(session.director().is_locked());
  for (int i = 0; i < 10; ++i) {
    session.tick(1.0, {0U, 1280U, 720U});
  }
  REQUIRE(session.director().current_preset()->id == initial_id);

  // Banning current marks it banned, persists it, and switches away.
  REQUIRE(session.director().ban_current());
  REQUIRE(repo.saved_preferences_.at(initial_id) == std::make_pair(true, true));
  REQUIRE(session.director().current_preset()->id != initial_id);
  REQUIRE(session.director().catalog().find(initial_id)->banned);
}

TEST_CASE("Director updates engine mesh size and internal render target when governor steps down",
          "[app][director][governor]") {
  ports::FixedClock clock(1.0 / 60.0);
  contract::NullVisualizerEngine engine;
  MemoryPresetRepository repo(make_presets());
  ports::DeterministicRng rng(11);

  app::DirectorConfig cfg;
  cfg.governor.down_hold_frames = 5;
  cfg.governor.cooldown_frames = 2;

  app::Session session(clock, nullptr, &engine, &repo, nullptr, &rng, cfg);
  session.start();

  // Initial frame sets High mesh (48x36) and 1920x1080 target.
  session.tick(1.0 / 60.0, {0U, 1920U, 1080U}, 8.0);
  REQUIRE(engine.mesh_w() == 48U);
  REQUIRE(engine.mesh_h() == 36U);
  REQUIRE(engine.last_target().width == 1920U);
  REQUIRE(engine.last_target().height == 1080U);

  // Sustained 22 ms GPU frames drive scale down to 0.50x and Low mesh (24x18).
  for (int i = 0; i < 60; ++i) {
    session.tick(1.0 / 60.0, {0U, 1920U, 1080U}, 22.0);
  }
  REQUIRE(session.director().latest_resolution().scale == Catch::Approx(0.50F));
  REQUIRE(engine.mesh_w() == 24U);
  REQUIRE(engine.mesh_h() == 18U);
  REQUIRE(engine.last_target().width == 960U);
  REQUIRE(engine.last_target().height == 540U);
  REQUIRE(engine.mesh_updates().size() == 3U); // High -> Medium -> Low.
}

} // namespace
} // namespace spectrae
