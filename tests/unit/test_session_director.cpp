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
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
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
static_assert(!std::is_copy_constructible_v<app::UserLibrary>);
static_assert(!std::is_copy_assignable_v<app::UserLibrary>);
static_assert(!std::is_move_constructible_v<app::UserLibrary>);
static_assert(!std::is_move_assignable_v<app::UserLibrary>);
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
    ++writes_;
    saved_preferences_[std::string(id)] = {favorite, banned};
    return true;
  }

  bool save_preferences(std::span<const core::PresetMetadata> presets) override {
    ++writes_;
    for (const auto& preset : presets) {
      saved_preferences_[preset.id] = {preset.favorite, preset.banned};
    }
    return true;
  }

  int writes_ = 0;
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

core::PresetMetadata with_motion(const std::string& id, float motion, const char* path = "x.milk") {
  core::PresetMetadata preset{id, id, path, core::PresetTier::TvSafe};
  preset.avg_motion = motion;
  return preset;
}

constexpr ports::RenderTarget kTarget{0U, 640U, 360U};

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

TEST_CASE("A covered visual is not rendered or measured, but sound goes on", "[app][session]") {
  ports::FixedClock clock(1.0 / 60.0);
  ports::MemoryAudioSource audio(make_sine_wav(48000U, 48000U));
  contract::NullVisualizerEngine engine;
  MemoryPresetRepository repository(make_presets());
  app::Session session(clock, &audio, &engine, &repository);
  REQUIRE_FALSE(session.tick_covered());
  session.start();

  // No first visual before anything can be seen of it.
  REQUIRE(session.tick_covered());
  REQUIRE(session.director().current_preset() == nullptr);
  REQUIRE(engine.loaded_presets().empty());

  session.tick({0, 1280, 720});
  const std::string playing = session.director().current_preset()->id;
  session.director().set_paused(true);
  const std::uint64_t submissions = engine.audio_submissions();
  const std::uint64_t consumed = session.stats().audio_samples_consumed;
  for (int i = 0; i < 30; ++i) {
    session.tick_covered();
  }
  REQUIRE(engine.frames_rendered() == 1U);
  REQUIRE(session.stats().frames_rendered == 1U);
  REQUIRE(session.stats().p95_frame_ms == 0.0F);
  REQUIRE(engine.audio_submissions() == submissions + 30U);
  REQUIRE(session.stats().audio_samples_consumed > consumed);
  REQUIRE(session.director().latest_spectrum().rms > 0.0F);
  REQUIRE(session.director().current_preset()->id == playing);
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

TEST_CASE("Session persists favorites and bans, and Director enforces lock mode",
          "[app][director]") {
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
  REQUIRE(session.library().toggle_favorite());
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
  REQUIRE(session.library().ban_current());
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

  // First skip marks the preset broken in memory, advances, and never calls save_preference().
  REQUIRE(session.director().skip_broken_current());
  REQUIRE(session.director().catalog().find(first_id)->broken);
  REQUIRE_FALSE(session.director().catalog().find(first_id)->banned);
  REQUIRE(session.director().current_preset() != nullptr);
  REQUIRE(session.director().current_preset()->id != first_id);
  REQUIRE(repo.saved_preferences_.empty());

  // Skipping the last remaining preset clears current_preset(), returns false, and never persists.
  const std::string second_id = session.director().current_preset()->id;
  REQUIRE_FALSE(session.director().skip_broken_current());
  REQUIRE(session.director().catalog().find(second_id)->broken);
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

TEST_CASE("Director tells the engine the next preset ahead", "[app][director][prepare]") {
  std::vector<core::PresetMetadata> presets;
  for (int i = 0; i < 8; ++i) {
    presets.push_back(with_motion("p" + std::to_string(i), i < 4 ? 0.005F : 0.2F));
  }
  ports::FixedClock clock(1.0);
  contract::NullVisualizerEngine engine;
  MemoryPresetRepository repo(presets);
  app::DirectorConfig config;
  config.scheduler.auto_advance_seconds = 10.0;
  app::Session session(clock, nullptr, &engine, &repo, nullptr, nullptr, config);
  REQUIRE(session.start());
  app::Director& director = session.director();
  const std::vector<std::string>& prepared = engine.prepared_presets();

  REQUIRE(session.tick(kTarget));
  REQUIRE(prepared.size() == 1U);

  SECTION("for automatic changes, once each") {
    for (int i = 0; i < 100; ++i) {
      const std::string expected = prepared.back();
      const std::size_t loads = engine.loaded_presets().size();
      REQUIRE(session.tick(kTarget));
      if (engine.loaded_presets().size() > loads) {
        REQUIRE(engine.loaded_presets().back() == expected);
      }
    }
    CHECK(engine.loaded_presets().size() > 5U);
    CHECK(prepared.size() == engine.loaded_presets().size());
  }
  SECTION("for Next, and after a visual the user chose") {
    for (int i = 0; i < 20; ++i) {
      const std::string expected = prepared.back();
      REQUIRE(director.next_preset());
      REQUIRE(engine.loaded_presets().back() == expected);
      REQUIRE(session.tick(kTarget));
      REQUIRE(director.select_preset("p" + std::to_string(i % 8)));
      REQUIRE(session.tick(kTarget));
    }
  }
  SECTION("again when the user's choices change it") {
    const auto next_is_prepared = [&] {
      REQUIRE(session.tick(kTarget));
      const std::string expected = prepared.back();
      REQUIRE(director.next_preset());
      return engine.loaded_presets().back() == expected;
    };
    REQUIRE(director.set_pool(core::PlaybackPool::Calm));
    CHECK(next_is_prepared());
    REQUIRE(session.tick(kTarget));
    REQUIRE(session.library().set_favorite(prepared.back(), true));
    CHECK(next_is_prepared());
    REQUIRE(session.tick(kTarget));
    const std::array<std::string, 1> hidden{prepared.back()};
    REQUIRE(session.library().hide(hidden));
    REQUIRE(session.tick(kTarget));
    CHECK(prepared.back() != hidden.front());
    CHECK(next_is_prepared());
  }
  SECTION("while an opaque screen covers the visual") {
    REQUIRE(director.next_preset());
    const std::size_t before = prepared.size();
    session.tick_covered();
    CHECK(prepared.size() == before + 1U);
  }
  SECTION("skips unchanged hints on thumbnail updates and clears when nothing is eligible") {
    const std::size_t count_before_thumb = prepared.size();
    REQUIRE(session.library().set_preset_thumbnail("p0", "thumbs/p0.png"));
    REQUIRE(session.tick(kTarget));
    CHECK(prepared.size() == count_before_thumb);

    // Hide every preset so nothing remains eligible: Director must clear the hint.
    std::vector<std::string> all_ids;
    for (int i = 0; i < 8; ++i) {
      all_ids.push_back("p" + std::to_string(i));
    }
    REQUIRE(session.library().hide(all_ids));
    REQUIRE(session.tick(kTarget));
    REQUIRE(prepared.size() == count_before_thumb + 1U);
    CHECK(prepared.back().empty());

    // Subsequent frames while still empty do not repeat the clear.
    REQUIRE(session.tick(kTarget));
    CHECK(prepared.size() == count_before_thumb + 1U);
  }
  SECTION(
      "invalidates frame costs at both blend boundaries across hinted crossfades and fallback") {
    ports::FixedClock blend_clock(0.25);
    contract::NullVisualizerEngine blend_engine;
    MemoryPresetRepository blend_repo({
        {"p1", "Preset 1", "p1.milk", core::PresetTier::TvSafe},
        {"bad", "Broken", "invalid", core::PresetTier::TvSafe},
        {"p2", "Preset 2", "p2.milk", core::PresetTier::TvSafe},
        {"native:bars", "Bars", "native:bars", core::PresetTier::TvSafe},
    });
    app::DirectorConfig blend_cfg;
    blend_cfg.scheduler.auto_advance_seconds = 10.0;
    blend_cfg.scheduler.transition_seconds = 1.0;
    app::Session blend_session(blend_clock, nullptr, &blend_engine, &blend_repo, nullptr, nullptr,
                               blend_cfg);
    REQUIRE(blend_session.start());
    app::Director& d = blend_session.director();

    // First visual loads with no crossfade.
    REQUIRE(blend_session.tick(kTarget, 4.0));
    CHECK_FALSE(d.frame_cost_invalidated());
    REQUIRE(d.select_preset("p1"));
    REQUIRE(blend_session.tick(kTarget, 4.0));

    // Selecting a broken preset falls back to a valid one without losing hint sync.
    REQUIRE(d.select_preset("bad"));
    CHECK(d.catalog().find("bad")->broken);
    REQUIRE(d.current_preset() != nullptr);
    REQUIRE(d.current_preset()->id != "bad");
    REQUIRE(blend_session.tick(kTarget, 4.0));

    // Crossfade p1 -> p2 invalidates frame costs on entry, holds scale during blend, and
    // invalidates again when the blend ends.
    REQUIRE(d.select_preset("p1"));
    // Advance past any prior blend so we enter cleanly from non-blending state.
    for (int i = 0; i < 6; ++i) {
      REQUIRE(blend_session.tick(kTarget, 4.0));
    }
    CHECK_FALSE(d.frame_cost_invalidated());

    REQUIRE(d.select_preset("p2"));
    REQUIRE(blend_session.tick(kTarget, 24.0));
    CHECK(d.frame_cost_invalidated()); // Blend start boundary.
    CHECK(d.latest_resolution().scale == 1.0F);

    bool saw_end_invalidation = false;
    for (int i = 0; i < 6; ++i) {
      REQUIRE(blend_session.tick(kTarget, 24.0));
      if (d.frame_cost_invalidated()) {
        saw_end_invalidation = true;
        break;
      }
    }
    CHECK(saw_end_invalidation); // Blend end boundary.

    // Native switch is a hard cut and ends any crossfade hold immediately.
    REQUIRE(d.select_preset("p1"));
    REQUIRE(blend_session.tick(kTarget, 24.0));
    CHECK(d.frame_cost_invalidated());
    REQUIRE(d.select_preset("native:bars"));
    REQUIRE(blend_session.tick(kTarget, 24.0));
    CHECK(d.frame_cost_invalidated());
  }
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

  // Stepping forward tries any remaining bad presets, marks them broken in memory, and lands
  // on the only valid preset.
  for (int i = 0; i < 4; ++i) {
    REQUIRE(session.director().next_preset());
    REQUIRE(session.director().current_preset()->id == "good");
  }
  REQUIRE(session.director().catalog().find("bad1")->broken);
  REQUIRE(session.director().catalog().find("bad2")->broken);
  REQUIRE_FALSE(session.director().catalog().find("good")->broken);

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

TEST_CASE("Director applies the bass reaction once, to both the analyzer and the engine",
          "[app][director][audio]") {
  const core::WavData tone =
      core::generate_sine({.sample_rate = 48000, .channels = 2, .duration_seconds = 1.0}, 60.0);
  // Plays 30 frames; returns the last block the engine got and what the analyzer saw.
  const auto play = [&tone](int percent) {
    ports::MemoryAudioSource audio(tone);
    contract::NullVisualizerEngine engine;
    core::PresetCatalog catalog;
    app::Director director(catalog, &audio, &engine);
    CHECK(director.bass_reaction_percent() == 100);
    director.set_bass_reaction_percent(percent);
    CHECK(director.bass_reaction_percent() == percent);
    CHECK(engine.bass_reaction_percent() == percent);
    for (std::uint64_t i = 0; i < 30; ++i) {
      director.step({static_cast<double>(i) / 60.0, 1.0 / 60.0, i}, {0U, 640U, 360U});
    }
    return std::pair{engine.last_audio(), director.latest_spectrum()};
  };
  const auto peak = [](const std::vector<float>& pcm) {
    return *std::max_element(pcm.begin(), pcm.end());
  };

  const auto [plain, plain_spectrum] = play(100);
  CHECK(std::equal(plain.begin(), plain.end(), tone.samples.begin() + 29 * 1600));
  const auto [cut, cut_spectrum] = play(0);
  const auto [boost, boost_spectrum] = play(200);
  // 60 Hz moves by -11.6 dB and +5.8 dB. Filtering twice would double that.
  CHECK(peak(cut) / peak(plain) == Catch::Approx(0.263).margin(0.02));
  CHECK(peak(boost) / peak(plain) == Catch::Approx(1.95).margin(0.05));
  CHECK(cut_spectrum.bass / plain_spectrum.bass == Catch::Approx(0.263).margin(0.02));
  CHECK(boost_spectrum.bass / plain_spectrum.bass == Catch::Approx(1.95).margin(0.05));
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
  REQUIRE_FALSE(minimal_session.library().toggle_favorite());
  REQUIRE_FALSE(minimal_session.library().ban_current());
  REQUIRE(engine.frames_rendered() == 1U);

  ReadOnlyPresetRepository readonly_repo(make_presets());
  app::Session readonly_session(clock, nullptr, &engine, &readonly_repo);
  readonly_session.start();
  readonly_session.tick({0U, 640U, 360U});
  const std::string first_id = readonly_session.director().current_preset()->id;
  REQUIRE_FALSE(readonly_session.library().toggle_favorite());
  REQUIRE(readonly_session.director().catalog().find(first_id)->favorite);
  REQUIRE_FALSE(readonly_session.library().ban_current());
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

  // Selecting a preset that fails to load marks it broken in memory and recovers to a valid preset.
  REQUIRE(session.director().select_preset("broken"));
  REQUIRE(session.director().catalog().find("broken")->broken);
  REQUIRE_FALSE(session.director().catalog().find("broken")->banned);
  REQUIRE(session.director().current_preset() != nullptr);
  REQUIRE(session.director().current_preset()->id != "broken");
  REQUIRE_FALSE(session.director().select_preset("broken"));
}

TEST_CASE("Director set_pool switches at once only when the current preset is outside the pool",
          "[app][director][pool]") {
  using core::PlaybackPool;
  ports::FixedClock clock(1.0);
  contract::NullVisualizerEngine engine;
  MemoryPresetRepository repo({with_motion("calm-1", 0.01F), with_motion("calm-2", 0.01F),
                               with_motion("flow-1", 0.03F), with_motion("flow-2", 0.03F)});
  ports::DeterministicRng rng(3);
  app::Session session(clock, nullptr, &engine, &repo, nullptr, &rng);
  app::Director& director = session.director();
  app::UserLibrary& library = session.library();
  session.start();

  // Before the first pick nothing is loaded; the first frame already respects the pool.
  REQUIRE(director.pool() == PlaybackPool::Everything);
  REQUIRE(director.set_pool(PlaybackPool::Calm));
  REQUIRE(director.current_preset() == nullptr);
  session.tick(kTarget);
  REQUIRE(director.current_preset()->id.starts_with("calm-"));

  // Outside the new pool: switches at once, even while locked.
  REQUIRE(director.toggle_lock());
  REQUIRE(director.set_pool(PlaybackPool::Flow));
  REQUIRE(director.pool() == PlaybackPool::Flow);
  REQUIRE(director.current_preset()->id.starts_with("flow-"));
  REQUIRE(director.is_locked());

  // Inside the new pool: keeps playing.
  const std::string current = director.current_preset()->id;
  const std::uint64_t loaded = director.presets_loaded();
  REQUIRE(director.set_pool(PlaybackPool::Everything));
  REQUIRE(director.set_pool(PlaybackPool::Flow));
  REQUIRE(director.current_preset()->id == current);
  REQUIRE(director.presets_loaded() == loaded);

  // Empty pools are rejected and change nothing.
  REQUIRE_FALSE(director.set_pool(PlaybackPool::Wild));
  REQUIRE_FALSE(director.set_pool(PlaybackPool::Liked));
  REQUIRE(director.pool() == PlaybackPool::Flow);
  REQUIRE(director.current_preset()->id == current);
  REQUIRE(director.presets_loaded() == loaded);

  REQUIRE(library.set_favorite("calm-2", true));
  REQUIRE(director.set_pool(PlaybackPool::Liked));
  REQUIRE(director.current_preset()->id == "calm-2");

  // A library pick may leave the pool; the next change returns to it.
  REQUIRE(director.select_preset("flow-1"));
  REQUIRE(director.next_preset());
  REQUIRE(director.current_preset()->id == "calm-2");
}

TEST_CASE("UserLibrary set_favorite sets an exact value and persists it", "[app][library]") {
  ports::FixedClock clock(1.0);
  contract::NullVisualizerEngine engine;
  MemoryPresetRepository repo(make_presets());
  app::Session session(clock, nullptr, &engine, &repo);
  app::UserLibrary& library = session.library();

  REQUIRE(library.set_favorite("p2", true));
  REQUIRE(library.set_favorite("p2", true));
  REQUIRE(library.catalog().find("p2")->favorite);
  REQUIRE(session.director().catalog().find("p2")->favorite);
  REQUIRE(repo.saved_preferences_.at("p2") == std::make_pair(true, false));
  REQUIRE(library.set_favorite("p2", false));
  REQUIRE(repo.saved_preferences_.at("p2") == std::make_pair(false, false));
  REQUIRE_FALSE(library.set_favorite("missing", true));
  REQUIRE(repo.saved_preferences_.size() == 1U);
}

TEST_CASE("UserLibrary unhide restores user bans and persists them", "[app][library]") {
  ports::FixedClock clock(1.0);
  contract::NullVisualizerEngine engine;
  MemoryPresetRepository repo(make_presets());
  ports::DeterministicRng rng(7);
  app::Session session(clock, nullptr, &engine, &repo, nullptr, &rng);
  app::Director& director = session.director();
  app::UserLibrary& library = session.library();
  session.start();
  session.tick(kTarget);

  const std::string first = director.current_preset()->id;
  REQUIRE(library.toggle_favorite());
  REQUIRE(library.ban_current());
  const std::string second = director.current_preset()->id;
  REQUIRE(library.ban_current());
  REQUIRE(library.hidden_count() == 2U);

  // Undo: lift the ban, keep the like, then go back to the preset.
  REQUIRE_FALSE(director.select_preset(first));
  REQUIRE(library.unhide(first));
  REQUIRE(repo.saved_preferences_.at(first) == std::make_pair(true, false));
  REQUIRE(library.hidden_count() == 1U);
  REQUIRE(director.select_preset(first));
  REQUIRE(director.current_preset()->id == first);

  REQUIRE_FALSE(library.unhide(first));
  REQUIRE_FALSE(library.unhide("missing"));

  REQUIRE(library.unhide_all());
  REQUIRE(library.hidden_count() == 0U);
  REQUIRE(repo.saved_preferences_.at(second) == std::make_pair(false, false));
  REQUIRE(library.unhide_all());
}

TEST_CASE("UserLibrary hide bans a set, persists it, and leaves a hidden current preset",
          "[app][library]") {
  ports::FixedClock clock(1.0);
  contract::NullVisualizerEngine engine;
  MemoryPresetRepository repo(
      {with_motion("a", 0.01F), with_motion("b", 0.01F), with_motion("c", 0.01F)});
  ports::DeterministicRng rng(7);
  app::Session session(clock, nullptr, &engine, &repo, nullptr, &rng);
  app::Director& director = session.director();
  app::UserLibrary& library = session.library();
  session.start();
  session.tick(kTarget);

  REQUIRE(director.select_preset("a"));
  REQUIRE(library.hide(std::vector<std::string>{"b"}));
  REQUIRE(director.current_preset()->id == "a"); // Not hidden, so it stays.
  REQUIRE(library.unhide_all());
  repo.writes_ = 0;
  REQUIRE(library.hide(std::vector<std::string>{"a", "b"}));
  CHECK(repo.writes_ == 1);
  REQUIRE(director.current_preset()->id == "c");
  REQUIRE(repo.saved_preferences_.at("a").second);
  REQUIRE(repo.saved_preferences_.at("b").second);
  repo.writes_ = 0;
  REQUIRE(library.unhide_all());
  CHECK(repo.writes_ == 1);
  REQUIRE(library.hide(std::vector<std::string>{"a", "b"}));
  REQUIRE_FALSE(library.hide(std::vector<std::string>{"missing"}));

  // Nothing is left to play.
  REQUIRE(library.hide(std::vector<std::string>{"c"}));
  REQUIRE(director.current_preset() == nullptr);
}

TEST_CASE("UserLibrary keeps broken presets out of the hidden ones", "[app][library]") {
  ports::FixedClock clock(1.0);
  contract::NullVisualizerEngine engine;
  MemoryPresetRepository repo({with_motion("good-1", 0.01F), with_motion("good-2", 0.01F),
                               with_motion("bad", 0.06F, "invalid")});
  ports::DeterministicRng rng(7);
  app::Session session(clock, nullptr, &engine, &repo, nullptr, &rng);
  app::Director& director = session.director();
  app::UserLibrary& library = session.library();
  session.start();
  REQUIRE(director.set_pool(core::PlaybackPool::Calm)); // Keeps the first pick off "bad".
  session.tick(kTarget);

  // One preset fails to load, one fails while rendering.
  REQUIRE(director.select_preset("bad"));
  const std::string skipped = director.current_preset()->id;
  REQUIRE(director.skip_broken_current());
  REQUIRE(library.hidden_count() == 0U);

  REQUIRE_FALSE(library.unhide("bad"));
  REQUIRE(library.unhide_all());
  REQUIRE(repo.saved_preferences_.empty());
  REQUIRE_FALSE(director.select_preset("bad"));
  REQUIRE_FALSE(director.select_preset(skipped));

  // Liking a broken preset does not store a ban.
  REQUIRE(library.set_favorite("bad", true));
  REQUIRE(repo.saved_preferences_.at("bad") == std::make_pair(true, false));
  REQUIRE_FALSE(director.set_pool(core::PlaybackPool::Liked));
}

TEST_CASE("Director forwards pace and pause to the scheduler", "[app][director][pace]") {
  ports::FixedClock clock(1.0);
  contract::NullVisualizerEngine engine;
  MemoryPresetRepository repo(make_presets());
  ports::DeterministicRng rng(7);
  app::Session session(clock, nullptr, &engine, &repo, nullptr, &rng);
  app::Director& director = session.director();
  session.start();

  REQUIRE_FALSE(director.seconds_until_next().has_value());
  director.set_auto_advance_seconds(10.0);
  REQUIRE(director.auto_advance_seconds() == 10.0);
  session.tick(kTarget);
  session.tick(kTarget);
  REQUIRE(director.seconds_until_next() == 9.0);

  director.set_paused(true);
  REQUIRE(director.is_paused());
  for (int i = 0; i < 30; ++i) {
    session.tick(kTarget);
  }
  REQUIRE(director.seconds_until_next() == 9.0);
  REQUIRE(director.presets_loaded() == 1U);

  director.set_paused(false);
  for (int i = 0; i < 9; ++i) {
    session.tick(kTarget);
  }
  REQUIRE(director.presets_loaded() == 2U);
  REQUIRE(director.toggle_lock());
  REQUIRE_FALSE(director.seconds_until_next().has_value());
}

core::PresetMetadata with_flashes(const std::string& id, float flashes,
                                  const char* path = "x.milk") {
  core::PresetMetadata preset{id, id, path, core::PresetTier::TvSafe};
  preset.flashes_per_second = flashes;
  return preset;
}

TEST_CASE("Director set_skip_flashing replaces a flashing preset at once",
          "[app][director][flashing]") {
  ports::FixedClock clock(1.0);
  contract::NullVisualizerEngine engine;
  MemoryPresetRepository repo({with_flashes("strobe-1", 12.0F), with_flashes("strobe-2", 4.0F),
                               with_flashes("bad", 0.0F, "invalid"), with_flashes("steady", 2.0F)});
  app::Session session(clock, nullptr, &engine, &repo);
  app::Director& director = session.director();
  session.start();

  REQUIRE(director.select_preset("strobe-1"));
  REQUIRE(engine.last_transition_seconds() > 0.0);
  director.toggle_lock();
  director.set_skip_flashing(true);
  CHECK(director.skip_flashing());
  CHECK(director.is_locked());
  CHECK(director.current_preset()->id == "steady");
  // A cut: during a blend the flashing preset would stay on screen.
  CHECK(engine.last_transition_seconds() == 0.0);

  // Neither repeating it nor turning it off touches a preset that may play.
  const std::uint64_t loaded = director.presets_loaded();
  director.set_skip_flashing(true);
  director.set_skip_flashing(false);
  director.set_skip_flashing(true);
  CHECK(director.presets_loaded() == loaded);

  // A library pick still plays it, and picking a pool again leaves it.
  REQUIRE(director.select_preset("strobe-2"));
  session.tick(kTarget);
  CHECK(director.current_preset()->id == "strobe-2");
  REQUIRE(director.set_pool(core::PlaybackPool::Everything));
  CHECK(director.current_preset()->id == "steady");

  CHECK_FALSE(director.previous_preset());
  CHECK(director.current_preset()->id == "steady");
}

TEST_CASE("Director skips flashing presets from the first pick on", "[app][director][flashing]") {
  for (std::uint64_t seed = 0; seed < 20; ++seed) {
    ports::FixedClock clock(1.0);
    contract::NullVisualizerEngine engine;
    MemoryPresetRepository repo({with_flashes("strobe-1", 12.0F), with_flashes("strobe-2", 4.0F),
                                 with_flashes("steady", 2.0F)});
    app::Session session(clock, nullptr, &engine, &repo, nullptr, nullptr, {.seed = seed});
    session.start();
    session.director().set_skip_flashing(true);
    session.tick(kTarget);
    REQUIRE(engine.loaded_presets() == std::vector<std::string>{"steady"});
  }
}

TEST_CASE("Director stops when the user's choices leave nothing to play",
          "[app][director][flashing]") {
  ports::FixedClock clock(1.0);
  contract::NullVisualizerEngine engine;
  MemoryPresetRepository repo({with_flashes("strobe", 12.0F), with_flashes("steady", 2.0F)});
  app::Session session(clock, nullptr, &engine, &repo);
  app::Director& director = session.director();
  app::UserLibrary& library = session.library();
  session.start();
  session.tick(kTarget);
  REQUIRE(director.select_preset("strobe"));
  director.set_skip_flashing(true);
  REQUIRE(director.current_preset()->id == "steady");
  REQUIRE(library.ban_current());
  CHECK(director.current_preset() == nullptr);
  CHECK_FALSE(director.next_preset());

  // Picked by hand it plays, until the next automatic change finds nothing.
  REQUIRE(director.select_preset("strobe"));
  for (int second = 0; second < 25; ++second) { // Longer than the default interval.
    session.tick(kTarget);
  }
  CHECK(director.current_preset() == nullptr);

  // It resumes on the next frame, without blending from the preset it stopped.
  REQUIRE(library.unhide("steady"));
  session.tick(kTarget);
  REQUIRE(director.current_preset() != nullptr);
  CHECK(director.current_preset()->id == "steady");
  CHECK(engine.last_transition_seconds() == 0.0);
}

TEST_CASE("Director plays the last resort while the user's choices leave nothing",
          "[app][director][last-resort]") {
  ports::FixedClock clock(1.0);
  contract::NullVisualizerEngine engine;
  MemoryPresetRepository repo(
      {with_flashes("strobe", 12.0F), with_flashes("a", 2.0F), with_flashes("bars", 0.0F)});
  app::Session session(clock, nullptr, &engine, &repo, nullptr, nullptr,
                       {.last_resort_id = "bars"});
  app::Director& director = session.director();
  app::UserLibrary& library = session.library();
  session.start();
  session.tick(kTarget);
  const auto playing = [&director] {
    const core::PresetMetadata* preset = director.current_preset();
    return preset == nullptr ? std::string() : preset->id;
  };

  // Not hidden, it is a preset like the others.
  REQUIRE(director.select_preset("bars"));
  REQUIRE(director.next_preset());
  CHECK(playing() != "bars");

  REQUIRE(director.select_preset("bars"));
  REQUIRE(library.ban_current());
  CHECK(playing() != "bars");
  director.set_skip_flashing(true);
  CHECK(playing() == "a");
  REQUIRE(library.ban_current());
  CHECK(playing() == "bars");
  CHECK(library.hidden_count() == 2U); // It stays hidden.

  // It stays on, without loading again.
  const std::uint64_t loaded = director.presets_loaded();
  for (int second = 0; second < 45; ++second) {
    session.tick(kTarget);
    REQUIRE(playing() == "bars");
  }
  CHECK_FALSE(director.next_preset());
  CHECK(playing() == "bars");
  CHECK(director.presets_loaded() == loaded);

  // The next frame leaves it as soon as something may play again.
  director.set_skip_flashing(false);
  session.tick(kTarget);
  CHECK(playing() == "strobe");

  // With Stay on, Restore all leaves it on like any visual.
  REQUIRE(library.ban_current());
  REQUIRE(playing() == "bars");
  director.toggle_lock();
  REQUIRE(library.unhide_all());
  for (int second = 0; second < 45; ++second) {
    session.tick(kTarget);
    REQUIRE(playing() == "bars");
  }
  director.toggle_lock();
  session.tick(kTarget);
  CHECK(playing() != "bars");

  // One that does not work is no last resort.
  REQUIRE(library.hide(std::vector<std::string>{"strobe", "a", "bars"}));
  REQUIRE(playing() == "bars");
  CHECK_FALSE(director.skip_broken_current());
  CHECK(playing().empty());
}

TEST_CASE("UserLibrary counts only liked presets with a file as exportable", "[app][library]") {
  ports::FixedClock clock(1.0);
  contract::NullVisualizerEngine engine;
  core::PresetMetadata drawn = with_motion("drawn", 0.01F);
  drawn.built_in = true;
  drawn.favorite = true;
  core::PresetMetadata hidden = with_motion("hidden", 0.01F);
  hidden.favorite = true;
  hidden.banned = true;
  MemoryPresetRepository repo({drawn, hidden, with_motion("file", 0.01F)});
  app::Session session(clock, nullptr, &engine, &repo);
  app::UserLibrary& library = session.library();
  CHECK(library.liked_count() == 1U);
  CHECK(library.exportable_count() == 0U);
  REQUIRE(library.set_favorite("file", true));
  CHECK(library.exportable_count() == 1U);
}

TEST_CASE("Beats and visual changes follow real time at any frame rate",
          "[app][director][pacing]") {
  // Steady 55 Hz bass: no beat once the running average has settled.
  const core::WavData bass = core::generate_sine({48000U, 2, 11.0}, 55.0, 0.5F);
  for (const double fps : {30.0, 60.0, 144.0, 500.0, 1000.0}) {
    CAPTURE(fps);
    ports::MemoryAudioSource audio(bass);
    contract::NullVisualizerEngine engine;
    MemoryPresetRepository repository(make_presets());
    app::DirectorConfig config;
    config.scheduler.auto_advance_seconds = 5.0;
    ports::FixedClock clock(1.0 / fps);
    app::Session session(clock, &audio, &engine, &repository, nullptr, nullptr, config);
    app::Director& director = session.director();
    const auto frames = static_cast<std::uint64_t>(10.0 * fps);
    std::uint64_t beats = 0;
    std::size_t samples = 0;
    for (std::uint64_t i = 1; i <= frames; ++i) {
      const app::StepResult step =
          director.step({static_cast<double>(i) / fps, 1.0 / fps, i}, {0U, 640U, 360U});
      samples += step.audio_samples_consumed;
      if (static_cast<double>(i) / fps > 3.0 && step.audio_samples_consumed > 0U &&
          director.latest_spectrum().beat_detected) {
        ++beats;
      }
    }
    CHECK(beats == 0U);
    CHECK(static_cast<double>(samples) == Catch::Approx(960000.0).epsilon(0.005));
    CHECK(engine.frames_rendered() == frames);
    CHECK(engine.audio_submissions() <= 1600U);
    CHECK(director.presets_loaded() ==
          2U); // At the start and after 5 s; the next is due past 10 s.
  }
}

TEST_CASE("The governor waits as long at 1000 fps as at 120 fps before it raises the scale",
          "[app][director][pacing]") {
  const auto seconds_to_full_scale = [](double fps) {
    app::DirectorConfig config;
    config.governor.initial_scale = 0.5F;
    contract::NullVisualizerEngine engine;
    core::PresetCatalog catalog;
    app::Director director(catalog, nullptr, &engine, nullptr, nullptr, config);
    for (std::uint64_t i = 1; i < 100000U; ++i) {
      const double now = static_cast<double>(i) / fps;
      if (director.step({now, 1.0 / fps, i}, {0U, 640U, 360U}, 1.0).resolution.scale == 1.0F) {
        return now;
      }
    }
    return 0.0;
  };
  CHECK(seconds_to_full_scale(120.0) == Catch::Approx(0.75).margin(0.02));
  CHECK(seconds_to_full_scale(1000.0) > 0.5);
}

// Above 60 fps only some frames run an animation step. At 240 fps that is every fourth, and every
// second gives the governor a sample, so it could miss all of them.
TEST_CASE("The governor sees the frames that run an animation step at any frame rate",
          "[app][director][pacing]") {
  for (const int fps : {120, 180, 240, 960}) {
    for (int phase = 0; phase < fps / 60; ++phase) {
      INFO(fps << " fps, phase " << phase);
      contract::NullVisualizerEngine engine;
      core::PresetCatalog catalog;
      app::Director director(catalog, nullptr, &engine);
      for (int i = 1; i <= fps; ++i) {
        const double cost = i % (fps / 60) == phase ? 20.0 : 1.0;
        director.step({static_cast<double>(i) / fps, 1.0 / fps, static_cast<std::uint64_t>(i)},
                      {0U, 640U, 360U}, cost);
      }
      CHECK(director.latest_resolution().scale < 1.0F);
    }
  }
}

TEST_CASE("A crossfade holds the render scale until the new visual plays alone",
          "[app][director][governor][crossfade]") {
  const double fps = GENERATE(30.0, 60.0, 120.0, 240.0);
  CAPTURE(fps);
  core::FixedStepClock clock(1.0 / fps);
  core::PresetCatalog catalog;
  for (auto preset : make_presets()) {
    catalog.add(std::move(preset));
  }
  contract::NullVisualizerEngine engine;
  app::Director director(catalog, nullptr, &engine);
  REQUIRE(director.select_preset("p1"));
  director.step(clock.advance(), kTarget);
  REQUIRE(director.select_preset("p2"));

  const double end = clock.current().seconds + engine.last_transition_seconds();
  while (clock.current().seconds < end) {
    REQUIRE(director.step(clock.advance(), kTarget, 24.0).resolution.scale == 1.0F);
  }

  SECTION("solo frames fit the budget") {
    while (clock.current().seconds < end + 2.0) {
      REQUIRE(director.step(clock.advance(), kTarget, 4.0).resolution.scale == 1.0F);
    }
  }
  SECTION("solo frames are still too expensive") {
    while (clock.current().seconds < end + 0.75 && director.latest_resolution().scale == 1.0F) {
      director.step(clock.advance(), kTarget, 24.0);
    }
    CHECK(director.latest_resolution().scale == 0.875F);
  }
}

TEST_CASE("An interrupted crossfade follows the latest visual change",
          "[app][director][governor][crossfade]") {
  core::FixedStepClock clock;
  core::PresetCatalog catalog;
  for (auto preset : make_presets()) {
    catalog.add(std::move(preset));
  }
  contract::NullVisualizerEngine engine;
  app::Director director(catalog, nullptr, &engine);
  REQUIRE(director.select_preset("p1"));
  director.step(clock.advance(), kTarget);
  REQUIRE(director.select_preset("p2"));
  while (clock.current().seconds < 2.0) {
    director.step(clock.advance(), kTarget, 4.0);
  }
  REQUIRE(director.select_preset("p3"));
  const double end = clock.current().seconds + engine.last_transition_seconds();
  while (clock.current().seconds < end) {
    REQUIRE(director.step(clock.advance(), kTarget, 24.0).resolution.scale == 1.0F);
  }
}

TEST_CASE("A zero-length crossfade lets the governor respond immediately",
          "[app][director][governor][crossfade]") {
  core::FixedStepClock clock;
  core::PresetCatalog catalog;
  for (auto preset : make_presets()) {
    catalog.add(std::move(preset));
  }
  contract::NullVisualizerEngine engine;
  app::DirectorConfig config;
  config.scheduler.transition_seconds = 0.0;
  app::Director director(catalog, nullptr, &engine, nullptr, nullptr, config);
  REQUIRE(director.select_preset("p1"));
  director.step(clock.advance(), kTarget);
  REQUIRE(director.select_preset("p2"));
  REQUIRE(engine.last_transition_seconds() == 0.0);
  while (clock.current().seconds < 0.5 && director.latest_resolution().scale == 1.0F) {
    director.step(clock.advance(), kTarget, 24.0);
  }
  CHECK(director.latest_resolution().scale == 0.875F);
}

TEST_CASE("A visual selected under cover can finish its crossfade before it renders",
          "[app][director][governor][crossfade]") {
  core::FixedStepClock clock;
  core::PresetCatalog catalog;
  for (auto preset : make_presets()) {
    catalog.add(std::move(preset));
  }
  contract::NullVisualizerEngine engine;
  app::Director director(catalog, nullptr, &engine);
  REQUIRE(director.select_preset("p1"));
  director.step(clock.advance(), kTarget);
  while (clock.current().seconds < 4.0) {
    director.step_covered(clock.advance());
  }
  REQUIRE(director.select_preset("p2"));
  REQUIRE(engine.last_transition_seconds() > 0.0);
  const double start = clock.current().seconds;
  while (clock.current().seconds < start + 0.5 && director.latest_resolution().scale == 1.0F) {
    director.step(clock.advance(), kTarget, 24.0);
  }
  CHECK(director.latest_resolution().scale == 0.875F);
}

TEST_CASE("Director tells the engine whether frames may catch up", "[app][director][governor]") {
  contract::NullVisualizerEngine engine;
  core::PresetCatalog catalog;
  app::Director director(catalog, nullptr, &engine);
  const auto run = [&](double cost) {
    for (std::uint64_t i = 1; i <= 120; ++i) {
      director.step({static_cast<double>(i) / 60.0, 1.0 / 60.0, i}, {0U, 640U, 360U}, cost);
    }
    return engine.catch_up();
  };
  CHECK(run(3.0));
  CHECK_FALSE(run(20.0));
  CHECK(run(3.0));
}

} // namespace
} // namespace spectrae
