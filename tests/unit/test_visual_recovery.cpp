#include "ports/i_clock.hpp"
#include "ports/i_preset_repository.hpp"
#include "shell/host_support.hpp"
#include "shell/visual_recovery.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace spectrae {
namespace {

using shell::kSpectrumBarsId;
using shell::tick_with_recovery;

// Throws in the next `failures` frames.
class ThrowingEngine final : public ports::IVisualizerEngine {
public:
  [[nodiscard]] ports::EngineCapabilities capabilities() const override {
    return {};
  }
  void submit_audio(const core::AudioFrame& /*frame*/) override {}
  bool load_preset(const ports::PresetRef& /*preset*/,
                   const ports::Transition& transition) override {
    last_transition_seconds = transition.duration_seconds;
    return true;
  }
  void prepare_preset(const ports::PresetRef& /*preset*/) override {}
  void render_frame(const core::FrameTime& /*time*/,
                    const ports::RenderTarget& /*target*/) override {
    if (failures > 0) {
      --failures;
      throw std::runtime_error("GL: draw failed");
    }
    ++frames;
  }
  void set_mesh_size(std::uint32_t /*width*/, std::uint32_t /*height*/) override {}
  void set_bass_reaction_percent(int /*percent*/) override {}
  void set_catch_up(bool /*allowed*/) override {}

  int failures = 0;
  int frames = 0;
  double last_transition_seconds = -1.0;
};

class RecordingRepository final : public ports::IPresetRepository {
public:
  explicit RecordingRepository(std::vector<core::PresetMetadata> presets)
      : presets_(std::move(presets)) {}
  std::vector<core::PresetMetadata> list_presets() override {
    return presets_;
  }
  std::optional<std::string> read_preset_text(std::string_view /*id*/) override {
    return std::nullopt;
  }
  bool save_preference(std::string_view /*id*/, bool /*favorite*/, bool /*banned*/) override {
    ++saves;
    return true;
  }

  int saves = 0;

private:
  std::vector<core::PresetMetadata> presets_;
};

std::vector<std::string>& warnings() {
  static std::vector<std::string> lines;
  return lines;
}

struct RecoveryRig {
  ports::FixedClock clock{1.0 / 60.0};
  ThrowingEngine engine;
  RecordingRepository repository;
  app::Session session{clock, nullptr, &engine, &repository};
  std::vector<std::string> reported;

  explicit RecoveryRig(
      std::vector<core::PresetMetadata> presets = {{.id = "a", .name = "A", .path = "a.milk"},
                                                   {.id = "b", .name = "B", .path = "b.milk"},
                                                   {.id = "c", .name = "C", .path = "c.milk"},
                                                   shell::spectrum_bars_preset()})
      : repository(std::move(presets)) {
    warnings().clear();
    session.director().set_on_preset_broken(
        [this](const core::PresetMetadata& preset) { reported.push_back(preset.id); });
    session.start();
    // The first visual is always a MilkDrop one, so that Spectrum bars is left to fall back on.
    if (session.director().catalog().find("a") != nullptr) {
      REQUIRE(session.director().select_preset("a"));
    }
  }

  bool tick() {
    return tick_with_recovery(session, {0U, 64U, 64U}, 0.0,
                              [](const std::string& text) { warnings().push_back(text); });
  }
  [[nodiscard]] std::string playing() {
    const core::PresetMetadata* preset = session.director().current_preset();
    return preset != nullptr ? preset->id : "";
  }
  [[nodiscard]] bool broken(std::string_view id) {
    return session.director().catalog().find(id)->broken;
  }
};

TEST_CASE("a frame that renders needs no recovery", "[desktop][recovery]") {
  RecoveryRig rig;
  CHECK(rig.tick());
  CHECK(rig.playing() == "a");
  CHECK(rig.reported.empty());
  CHECK(warnings().empty());
}

TEST_CASE("a visual that fails to render is skipped for the session", "[desktop][recovery]") {
  RecoveryRig rig;
  rig.engine.failures = 1;
  REQUIRE(rig.tick());
  CHECK(rig.engine.frames == 1);
  CHECK(rig.playing() != "a");
  CHECK(rig.broken("a"));
  CHECK(rig.reported == std::vector<std::string>{"a"});
  CHECK(warnings() == std::vector<std::string>{"render failed (preset=a): GL: draw failed"});
  // A blend would render the failing visual again.
  CHECK(rig.engine.last_transition_seconds == 0.0);
  // Never hidden for good.
  CHECK(rig.repository.saves == 0);
  CHECK(rig.session.library().hidden_count() == 0U);
}

TEST_CASE("Spectrum bars plays when the next visual fails too", "[desktop][recovery]") {
  RecoveryRig rig;
  rig.engine.failures = 2;
  REQUIRE(rig.tick());
  CHECK(rig.engine.frames == 1);
  CHECK(rig.playing() == kSpectrumBarsId);
  CHECK(warnings().size() == 2U);
  CHECK(rig.repository.saves == 0);
  CHECK(rig.tick());
  CHECK(rig.playing() == kSpectrumBarsId);
}

TEST_CASE("an engine that always fails is given up", "[desktop][recovery]") {
  RecoveryRig rig;
  rig.engine.failures = 1000;
  CHECK_FALSE(rig.tick());
  CHECK(rig.engine.frames == 0);
  CHECK(warnings().size() == 3U);
  CHECK(rig.repository.saves == 0);
  CHECK(rig.session.library().hidden_count() == 0U);
}

TEST_CASE("without another visual the engine is given up", "[desktop][recovery]") {
  RecoveryRig only_one({{.id = "a", .name = "A", .path = "a.milk"}});
  only_one.engine.failures = 1;
  CHECK_FALSE(only_one.tick());
  CHECK(only_one.reported == std::vector<std::string>{"a"});

  RecoveryRig none({});
  CHECK_FALSE(none.tick());
}

} // namespace
} // namespace spectrae
