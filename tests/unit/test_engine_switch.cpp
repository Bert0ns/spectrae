#include "shell/engine_switch.hpp"
#include "shell/host_support.hpp"

#include "app/director.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace spectrae {
namespace {

using shell::EngineSwitch;

struct Log {
  std::vector<std::string> loaded;
  std::vector<std::string> prepared;
  std::vector<double> transitions;
  std::vector<double> rendered_at;
  std::vector<float> first_samples;
  std::uint32_t mesh_width = 0;
  int bass_percent = 100;
  bool catch_up = true;
};

class LoggingEngine final : public ports::IVisualizerEngine {
public:
  explicit LoggingEngine(Log& log) : log_(log) {}
  [[nodiscard]] ports::EngineCapabilities capabilities() const override {
    return {};
  }
  void submit_audio(const core::AudioFrame& frame) override {
    log_.first_samples.push_back(frame.interleaved_pcm.empty() ? 0.0F
                                                               : frame.interleaved_pcm.front());
  }
  bool load_preset(const ports::PresetRef& preset, const ports::Transition& transition) override {
    if (preset.id.ends_with("broken")) {
      return false;
    }
    log_.loaded.push_back(preset.id);
    log_.transitions.push_back(transition.duration_seconds);
    return true;
  }
  void prepare_preset(const ports::PresetRef& preset) override {
    log_.prepared.push_back(preset.id);
  }
  void render_frame(const core::FrameTime& time, const ports::RenderTarget& /*target*/) override {
    log_.rendered_at.push_back(time.seconds);
  }
  void set_mesh_size(std::uint32_t width, std::uint32_t /*height*/) override {
    log_.mesh_width = width;
  }
  void set_bass_reaction_percent(int percent) override {
    log_.bass_percent = percent;
  }
  void set_catch_up(bool allowed) override {
    log_.catch_up = allowed;
  }

private:
  Log& log_;
};

struct SwitchRig {
  Log milkdrop;
  Log native;
  EngineSwitch engine{std::make_unique<LoggingEngine>(milkdrop),
                      std::make_unique<LoggingEngine>(native)};
  double now = 0.0;

  void frame(float sample) {
    now += 1.0;
    const std::array<float, 2> pcm{sample, sample};
    engine.submit_audio({pcm, 48000U, 2U});
    engine.render_frame({now, 1.0, static_cast<std::uint64_t>(now)}, {0U, 64U, 64U});
  }
};

TEST_CASE("the engine switch shows the engine that draws the preset", "[desktop][engine-switch]") {
  SwitchRig rig;
  REQUIRE(rig.engine.load_preset({"a", "a.milk"}, {2.0}));
  CHECK_FALSE(rig.engine.native_shown());
  CHECK(rig.engine.switches() == 0U);
  rig.frame(0.1F);
  REQUIRE(rig.engine.load_preset({"b", "b.milk"}, {2.0}));
  CHECK(rig.milkdrop.transitions.back() == 2.0); // Blends within one engine.

  REQUIRE(rig.engine.load_preset({"native:spectrum_bars", "native:spectrum_bars"}, {2.0}));
  CHECK(rig.engine.native_shown());
  CHECK(rig.engine.switches() == 1U);
  CHECK(rig.native.transitions.back() == 0.0);                 // Cuts between the two.
  CHECK(rig.native.first_samples == std::vector<float>{0.1F}); // No silent first frame.
  rig.frame(0.2F);
  rig.frame(0.3F);
  CHECK(rig.native.rendered_at.size() == 2U);
  CHECK(rig.milkdrop.rendered_at.size() == 1U); // Only the one on screen draws.

  REQUIRE(rig.engine.load_preset({"a", "a.milk"}, {2.0}));
  CHECK_FALSE(rig.engine.native_shown());
  CHECK(rig.engine.switches() == 2U);
  CHECK(rig.milkdrop.transitions.back() == 0.0);
  rig.frame(0.4F);
  // The time it was away did not pass for it.
  REQUIRE(rig.milkdrop.rendered_at.size() == 2U);
  CHECK(rig.milkdrop.rendered_at[1] - rig.milkdrop.rendered_at[0] <= 1.0);
  CHECK(rig.milkdrop.rendered_at[1] > rig.milkdrop.rendered_at[0]);
}

TEST_CASE("a hint about the next preset goes to the engine that draws it",
          "[desktop][engine-switch]") {
  SwitchRig rig;
  REQUIRE(rig.engine.load_preset({"a", "a.milk"}, {}));
  rig.engine.prepare_preset({"native:spectrum_bars", "native:spectrum_bars"});
  rig.engine.prepare_preset({"b", "b.milk"});
  rig.engine.prepare_preset({});
  CHECK(rig.native.prepared == std::vector<std::string>{"native:spectrum_bars", ""});
  CHECK(rig.milkdrop.prepared == std::vector<std::string>{"b", ""});
  CHECK_FALSE(rig.engine.native_shown());
}

TEST_CASE("a preset that fails to load leaves the engine on screen", "[desktop][engine-switch]") {
  SwitchRig rig;
  REQUIRE(rig.engine.load_preset({"a", "a.milk"}, {}));
  CHECK_FALSE(rig.engine.load_preset({"native:broken", ""}, {}));
  CHECK_FALSE(rig.engine.native_shown());
  CHECK(rig.engine.switches() == 0U);
}

TEST_CASE("Switching engines ends the governor's crossfade hold", "[desktop][engine-switch]") {
  SwitchRig rig;
  core::FixedStepClock clock;
  core::PresetCatalog catalog;
  catalog.add({"a", "A", "a.milk", core::PresetTier::TvSafe});
  catalog.add({"b", "B", "b.milk", core::PresetTier::TvSafe});
  catalog.add({"native:bars", "Bars", "native:bars", core::PresetTier::TvSafe});
  app::Director director(catalog, nullptr, &rig.engine);
  const ports::RenderTarget target{0U, 640U, 360U};

  REQUIRE(director.select_preset("a"));
  director.step(clock.advance(), target);
  REQUIRE(director.select_preset("b"));
  while (clock.current().seconds < 0.5) {
    REQUIRE(director.step(clock.advance(), target, 24.0).resolution.scale == 1.0F);
  }

  REQUIRE(director.select_preset("native:bars"));
  REQUIRE(rig.engine.native_shown());
  while (clock.current().seconds < 1.0 && director.latest_resolution().scale == 1.0F) {
    director.step(clock.advance(), target, 24.0);
  }
  CHECK(director.latest_resolution().scale == 0.875F);
}

TEST_CASE("settings reach both engines", "[desktop][engine-switch]") {
  SwitchRig rig;
  rig.engine.set_bass_reaction_percent(150);
  rig.engine.set_mesh_size(48U, 32U);
  rig.engine.set_catch_up(false);
  CHECK(rig.milkdrop.bass_percent == 150);
  CHECK(rig.native.bass_percent == 150);
  CHECK(rig.milkdrop.mesh_width == 48U);
  CHECK_FALSE(rig.milkdrop.catch_up);
  CHECK_FALSE(rig.native.catch_up);
}

TEST_CASE("the metered engine passes calls through and times loads and frames",
          "[desktop][metered-engine]") {
  class SlowEngine final : public ports::IVisualizerEngine {
  public:
    explicit SlowEngine(Log& log) : log_(log) {}
    [[nodiscard]] ports::EngineCapabilities capabilities() const override {
      return {"slow", true, true};
    }
    void submit_audio(const core::AudioFrame& frame) override {
      log_.first_samples.push_back(frame.interleaved_pcm.front());
    }
    bool load_preset(const ports::PresetRef& preset, const ports::Transition&) override {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
      log_.loaded.push_back(preset.id);
      return preset.id != "broken";
    }
    void prepare_preset(const ports::PresetRef& preset) override {
      log_.prepared.push_back(preset.id);
    }
    void render_frame(const core::FrameTime& time, const ports::RenderTarget&) override {
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
      log_.rendered_at.push_back(time.seconds);
    }
    void set_mesh_size(std::uint32_t width, std::uint32_t) override {
      log_.mesh_width = width;
    }
    void set_bass_reaction_percent(int percent) override {
      log_.bass_percent = percent;
    }
    void set_catch_up(bool allowed) override {
      log_.catch_up = allowed;
    }

  private:
    Log& log_;
  };

  Log log;
  shell::EngineWork work;
  shell::MeteredEngine engine(std::make_unique<SlowEngine>(log), work);
  CHECK(engine.capabilities().name == "slow");
  CHECK(engine.load_preset({"a", "a.milk"}, {}));
  CHECK(work.preset_loads == 1U);
  CHECK(work.load_ms >= 5.0);
  CHECK(work.render_ms == 0.0);
  CHECK_FALSE(engine.load_preset({"broken", "broken.milk"}, {}));
  CHECK(work.preset_loads == 2U); // A failed load takes time too.
  CHECK(log.loaded == std::vector<std::string>{"a", "broken"});

  const double load_ms = work.load_ms;
  engine.render_frame({3.0, 1.0, 1U}, {0U, 64U, 64U});
  CHECK(work.render_ms >= 2.0);
  CHECK(work.load_ms == load_ms);
  CHECK(log.rendered_at == std::vector<double>{3.0});

  const std::array<float, 2> pcm{0.5F, 0.5F};
  engine.submit_audio({pcm, 48000U, 2U});
  engine.set_mesh_size(48U, 32U);
  engine.set_bass_reaction_percent(150);
  engine.set_catch_up(false);
  engine.prepare_preset({"b", "b.milk"});
  CHECK(log.prepared == std::vector<std::string>{"b"});
  CHECK(log.first_samples == std::vector<float>{0.5F});
  CHECK(log.mesh_width == 48U);
  CHECK(log.bass_percent == 150);
  CHECK_FALSE(log.catch_up);
}

} // namespace
} // namespace spectrae
