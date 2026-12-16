#include "app/session.hpp"
#include "core/wav.hpp"
#include "ports/i_audio_source.hpp"
#include "ports/i_clock.hpp"
#include "ports/i_frame_sink.hpp"
#include "ports/i_preset_repository.hpp"
#include "ports/i_rng.hpp"

#include "contract/null_visualizer_engine.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace spectrae {
namespace {

static_assert(!std::is_copy_constructible_v<app::Director>);
static_assert(!std::is_copy_assignable_v<app::Director>);
static_assert(!std::is_move_constructible_v<app::Director>);
static_assert(!std::is_move_assignable_v<app::Director>);
static_assert(!std::is_copy_constructible_v<app::Session>);
static_assert(!std::is_copy_assignable_v<app::Session>);
static_assert(!std::is_move_constructible_v<app::Session>);
static_assert(!std::is_move_assignable_v<app::Session>);

class ReadOnlyPresetRepository final : public ports::IPresetRepository {
public:
  explicit ReadOnlyPresetRepository(std::vector<core::PresetMetadata> presets)
      : presets_(std::move(presets)) {}

  std::vector<core::PresetMetadata> list_presets() override {
    return presets_;
  }

  std::optional<std::string> read_preset_text(std::string_view /*id*/) override {
    return std::nullopt;
  }

private:
  std::vector<core::PresetMetadata> presets_;
};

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
    last_rgba_bytes = image.rgba.size();
  }

  std::uint64_t frames_consumed = 0;
  core::FrameTime last_time{};
  std::uint32_t last_width = 0;
  std::uint32_t last_height = 0;
  std::size_t last_rgba_bytes = 0;
};

class ZeroChannelAudioSource final : public ports::IAudioSource {
public:
  [[nodiscard]] ports::AudioSourceInfo info() const override {
    return {"zero-channels", 48000U, 0U};
  }

  std::size_t read(std::span<float> out) override {
    const std::size_t count = std::min<std::size_t>(out.size(), 512U);
    std::fill_n(out.begin(), count, 0.25F);
    return count;
  }
};

core::WavData make_sine_wav(std::uint32_t sample_rate, std::uint32_t frames,
                            std::uint32_t channels = 2U) {
  core::WavData wav;
  wav.sample_rate = sample_rate;
  wav.channels = channels;
  wav.samples.resize(static_cast<std::size_t>(frames) * channels);
  for (std::uint32_t i = 0; i < frames; ++i) {
    const float value = std::sin(2.0F * 3.14159265F * 440.0F * static_cast<float>(i) /
                                 static_cast<float>(sample_rate)) *
                        0.5F;
    for (std::uint32_t c = 0; c < channels; ++c) {
      wav.samples[static_cast<std::size_t>(i) * channels + c] = value;
    }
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
  REQUIRE_FALSE(session.tick(target));
  REQUIRE(engine.frames_rendered() == 0U);
  REQUIRE(sink.frames_consumed == 0U);

  REQUIRE(session.start());
  REQUIRE(session.is_running());

  // Tick at t=0.5 (first preset load), 1.0, 1.5, 2.0, 2.5 (auto-advance at delta >= 2.0s).
  // Without rendered RGBA bytes, IFrameSink::consume must not be called.
  for (int i = 0; i < 5; ++i) {
    REQUIRE(session.tick(target));
  }

  REQUIRE(engine.frames_rendered() == 5U);
  REQUIRE(sink.frames_consumed == 0U);
  REQUIRE(engine.loaded_presets().size() == 2U);
  REQUIRE(engine.loaded_presets()[0] != engine.loaded_presets()[1]);
  REQUIRE(engine.audio_samples_submitted() > 0U);
  REQUIRE(session.director().latest_spectrum().rms > 0.1F);

  // Mismatched RGBA size must not invoke IFrameSink::consume.
  const std::vector<std::uint8_t> short_rgba(128U, 0xFFU);
  REQUIRE(session.tick(target, 0.0, short_rgba));
  REQUIRE(sink.frames_consumed == 0U);

  // Matching RGBA8 frame buffer forwards cleanly to IFrameSink::consume.
  const std::vector<std::uint8_t> full_rgba(1280U * 720U * 4U, 0x7FU);
  REQUIRE(session.tick(target, 0.0, full_rgba));
  REQUIRE(sink.frames_consumed == 1U);
  REQUIRE(sink.last_width == 1280U);
  REQUIRE(sink.last_height == 720U);
  REQUIRE(sink.last_rgba_bytes == full_rgba.size());

  const app::SessionStats stats = session.stats();
  REQUIRE(stats.frames_rendered == 7U);
  REQUIRE(stats.presets_loaded == 2U);
  REQUIRE(stats.audio_samples_consumed == engine.audio_samples_submitted());
  REQUIRE(stats.current_scale == Catch::Approx(1.00F));

  // Stop gates ticking; start() resumes cleanly.
  session.stop();
  REQUIRE_FALSE(session.is_running());
  REQUIRE_FALSE(session.tick(target));
  REQUIRE(engine.frames_rendered() == 7U);

  REQUIRE(session.start());
  REQUIRE(session.is_running());
  REQUIRE(session.tick(target));
  REQUIRE(engine.frames_rendered() == 8U);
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
      session.tick({0U, 1280U, 720U});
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
  session.tick({0U, 1280U, 720U});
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
    session.tick({0U, 1280U, 720U});
  }
  REQUIRE(session.director().current_preset()->id == initial_id);

  // Banning current marks it banned, persists it, and switches away.
  REQUIRE(session.director().ban_current());
  REQUIRE(repo.saved_preferences_.at(initial_id) == std::make_pair(true, true));
  REQUIRE(session.director().current_preset()->id != initial_id);
  REQUIRE(session.director().catalog().find(initial_id)->banned);
}

TEST_CASE("Director skip_broken_current excludes preset in memory without persisting preference",
          "[app][director]") {
  ports::FixedClock clock(1.0);
  contract::NullVisualizerEngine engine;
  MemoryPresetRepository repo({
      {"p1", "Preset 1", "p1.milk", core::PresetTier::TvSafe},
      {"p2", "Preset 2", "p2.milk", core::PresetTier::TvSafe},
  });
  ports::DeterministicRng rng(19);

  app::Session session(clock, nullptr, &engine, &repo, nullptr, &rng);
  session.start();

  // Skipping before any preset is active is a no-op.
  REQUIRE_FALSE(session.director().skip_broken_current());
  REQUIRE(repo.saved_preferences_.empty());

  session.tick({0U, 1280U, 720U});
  const core::PresetMetadata* first = session.director().current_preset();
  REQUIRE(first != nullptr);
  const std::string first_id = first->id;

  // First skip marks the preset banned in memory, advances, and never calls save_preference().
  REQUIRE(session.director().skip_broken_current());
  REQUIRE(session.director().catalog().find(first_id)->banned);
  REQUIRE(session.director().current_preset() != nullptr);
  REQUIRE(session.director().current_preset()->id != first_id);
  REQUIRE(repo.saved_preferences_.empty());

  // Skipping the last remaining preset clears current_preset(), returns false, and never persists.
  const std::string second_id = session.director().current_preset()->id;
  REQUIRE_FALSE(session.director().skip_broken_current());
  REQUIRE(session.director().catalog().find(second_id)->banned);
  REQUIRE(session.director().current_preset() == nullptr);
  REQUIRE(repo.saved_preferences_.empty());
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
  session.tick({0U, 1920U, 1080U}, 8.0);
  REQUIRE(engine.mesh_w() == 48U);
  REQUIRE(engine.mesh_h() == 36U);
  REQUIRE(engine.last_target().width == 1920U);
  REQUIRE(engine.last_target().height == 1080U);

  // Sustained 22 ms GPU frames drive scale down to 0.50x and Low mesh (24x18).
  for (int i = 0; i < 60; ++i) {
    session.tick({0U, 1920U, 1080U}, 22.0);
  }
  REQUIRE(session.director().latest_resolution().scale == Catch::Approx(0.50F));
  REQUIRE(engine.mesh_w() == 24U);
  REQUIRE(engine.mesh_h() == 18U);
  REQUIRE(engine.last_target().width == 960U);
  REQUIRE(engine.last_target().height == 540U);
  REQUIRE(engine.mesh_updates().size() == 3U); // High -> Medium -> Low.
}

TEST_CASE("Director previous_preset restores history and rejects empty history",
          "[app][director]") {
  ports::FixedClock clock(1.0);
  contract::NullVisualizerEngine engine;
  MemoryPresetRepository repo(make_presets());
  ports::DeterministicRng rng(21);

  app::Session session(clock, nullptr, &engine, &repo, nullptr, &rng);
  session.start();

  // No history before first preset load.
  REQUIRE_FALSE(session.director().previous_preset());

  session.tick({0U, 1280U, 720U});
  const std::string first_id = session.director().current_preset()->id;
  REQUIRE_FALSE(session.director().previous_preset());

  REQUIRE(session.director().next_preset());
  const std::string second_id = session.director().current_preset()->id;
  REQUIRE(second_id != first_id);

  REQUIRE(session.director().previous_preset());
  REQUIRE(session.director().current_preset()->id == first_id);
  REQUIRE_FALSE(session.director().previous_preset());
}

TEST_CASE("Director recovers from failed load_preset and stays synced with engine",
          "[app][director]") {
  ports::FixedClock clock(1.0);
  contract::NullVisualizerEngine engine;
  MemoryPresetRepository repo({
      {"bad1", "Bad 1", "invalid", core::PresetTier::TvSafe},
      {"bad2", "Bad 2", "invalid", core::PresetTier::TvSafe},
      {"good", "Good", "good.milk", core::PresetTier::TvSafe},
  });
  ports::DeterministicRng rng(5);

  app::Session session(clock, nullptr, &engine, &repo, nullptr, &rng);
  session.start();

  REQUIRE(session.tick({0U, 1280U, 720U}));
  REQUIRE(session.director().current_preset() != nullptr);
  REQUIRE(session.director().current_preset()->id == "good");
  REQUIRE(session.director().presets_loaded() == 1U);
  REQUIRE(engine.loaded_presets() == std::vector<std::string>{"good"});

  // Stepping forward tries any remaining unbanned bad presets, bans them in memory, and lands on
  // the only valid preset.
  for (int i = 0; i < 4; ++i) {
    REQUIRE(session.director().next_preset());
    REQUIRE(session.director().current_preset()->id == "good");
  }
  REQUIRE(session.director().catalog().find("bad1")->banned);
  REQUIRE(session.director().catalog().find("bad2")->banned);
  REQUIRE_FALSE(session.director().catalog().find("good")->banned);

  // If all presets fail, current_preset remains synced with the engine (nullptr when none loaded).
  MemoryPresetRepository all_bad_repo({
      {"b1", "B1", "invalid", core::PresetTier::TvSafe},
      {"b2", "B2", "invalid", core::PresetTier::TvSafe},
  });
  app::Session failing_session(clock, nullptr, &engine, &all_bad_repo, nullptr, &rng);
  failing_session.start();
  REQUIRE(failing_session.tick({0U, 1280U, 720U}));
  REQUIRE(failing_session.director().current_preset() == nullptr);
  REQUIRE(failing_session.director().presets_loaded() == 0U);
}

TEST_CASE("Director handles mono and zero-channel audio sources safely", "[app][director][audio]") {
  ports::FixedClock clock(1.0 / 60.0);
  contract::NullVisualizerEngine engine;
  ports::MemoryAudioSource mono_audio(make_sine_wav(48000U, 48000U, 1U), "mono");

  app::Session mono_session(clock, &mono_audio, &engine);
  mono_session.start();
  REQUIRE(mono_session.tick({0U, 1280U, 720U}));
  REQUIRE(mono_session.stats().audio_samples_consumed == 800U);
  REQUIRE(engine.audio_samples_submitted() == 800U);
  REQUIRE(mono_session.director().latest_spectrum().rms > 0.1F);

  ZeroChannelAudioSource zero_audio;
  app::Session zero_session(clock, &zero_audio, &engine);
  zero_session.start();
  REQUIRE(zero_session.tick({0U, 1280U, 720U}));
  REQUIRE(zero_session.stats().audio_samples_consumed == 512U);
}

TEST_CASE("Director works with null optional dependencies and read-only repository",
          "[app][director]") {
  ports::FixedClock clock(1.0 / 60.0);
  ports::MemoryAudioSource audio(make_sine_wav(48000U, 4800U));
  contract::NullVisualizerEngine engine;

  app::Session minimal_session(clock, &audio, &engine);
  REQUIRE(minimal_session.start());
  REQUIRE(minimal_session.tick({0U, 640U, 360U}));
  REQUIRE(minimal_session.director().current_preset() == nullptr);
  REQUIRE_FALSE(minimal_session.director().toggle_favorite());
  REQUIRE_FALSE(minimal_session.director().ban_current());
  REQUIRE(engine.frames_rendered() == 1U);

  ReadOnlyPresetRepository readonly_repo(make_presets());
  app::Session readonly_session(clock, nullptr, &engine, &readonly_repo);
  readonly_session.start();
  readonly_session.tick({0U, 640U, 360U});
  const std::string first_id = readonly_session.director().current_preset()->id;
  REQUIRE_FALSE(readonly_session.director().toggle_favorite());
  REQUIRE(readonly_session.director().catalog().find(first_id)->favorite);
  REQUIRE_FALSE(readonly_session.director().ban_current());
  REQUIRE(readonly_session.director().catalog().find(first_id)->banned);
  REQUIRE(readonly_session.director().current_preset()->id != first_id);
}

TEST_CASE("Director select_preset jumps directly to an eligible preset and rejects invalid ones",
          "[app][director]") {
  ports::FixedClock clock(1.0);
  contract::NullVisualizerEngine engine;
  MemoryPresetRepository repo({
      {"p1", "Preset 1", "p1.milk", core::PresetTier::TvSafe},
      {"p2", "Preset 2", "p2.milk", core::PresetTier::TvSafe},
      {"p3", "Preset 3", "p3.milk", core::PresetTier::DesktopOnly},
      {"blocked", "Blocked", "blocked.milk", core::PresetTier::Blocked},
      {"broken", "Broken", "invalid", core::PresetTier::TvSafe},
  });
  ports::DeterministicRng rng(13);

  app::Session session(clock, nullptr, &engine, &repo, nullptr, &rng);
  session.start();
  REQUIRE(session.tick({0U, 1280U, 720U}));

  const std::string first_id = session.director().current_preset()->id;
  const std::string target_id = (first_id == "p3") ? "p2" : "p3";
  const std::uint64_t loaded_before = session.director().presets_loaded();

  // Unknown and blocked ids fail without changing the active preset or engine state.
  REQUIRE_FALSE(session.director().select_preset("does_not_exist"));
  REQUIRE_FALSE(session.director().select_preset("blocked"));
  REQUIRE(session.director().current_preset()->id == first_id);
  REQUIRE(session.director().presets_loaded() == loaded_before);

  // Works even while locked, triggers engine load, and pushes previous onto history.
  REQUIRE(session.director().toggle_lock());
  REQUIRE(session.director().select_preset(target_id));
  REQUIRE(session.director().current_preset()->id == target_id);
  REQUIRE(session.director().presets_loaded() == loaded_before + 1U);
  REQUIRE(engine.loaded_presets().back() == target_id);

  // Previous restores the preset that was playing before select_preset().
  REQUIRE(session.director().previous_preset());
  REQUIRE(session.director().current_preset()->id == first_id);

  // Selecting a preset that fails to load bans it in memory and recovers to a valid preset.
  REQUIRE(session.director().select_preset("broken"));
  REQUIRE(session.director().catalog().find("broken")->banned);
  REQUIRE(session.director().current_preset() != nullptr);
  REQUIRE(session.director().current_preset()->id != "broken");
  REQUIRE_FALSE(session.director().select_preset("broken"));
}

} // namespace
} // namespace spectrae
