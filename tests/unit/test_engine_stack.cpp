#include "ports/i_clock.hpp"
#include "shell/app_info.hpp"
#include "shell/controller.hpp"
#include "shell/engine_stack.hpp"
#include "shell/host_support.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>

#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace spectrae {
namespace {

using shell::EngineKind;
using shell::EngineStack;
using shell::EngineStackParts;

using Events = std::vector<std::string>;

// Logs "-name" when it goes.
class Traced {
public:
  Traced(std::string name, Events& events) : name_(std::move(name)), events_(events) {}
  ~Traced() {
    events_.push_back("-" + name_);
  }
  Traced(const Traced&) = delete;
  Traced& operator=(const Traced&) = delete;

private:
  std::string name_;
  Events& events_;
};

struct EngineBehavior {
  bool builds = true;
  bool loads = true;
  bool renders = true;
};

class FakeEngine final : public ports::IVisualizerEngine {
public:
  FakeEngine(std::string name, Events& events, const EngineBehavior& behavior)
      : behavior_(behavior), trace_(name, events) {
    events.push_back("+" + name);
  }
  [[nodiscard]] ports::EngineCapabilities capabilities() const override {
    return {};
  }
  void submit_audio(const core::AudioFrame& /*frame*/) override {}
  bool load_preset(const ports::PresetRef& /*preset*/,
                   const ports::Transition& /*transition*/) override {
    return behavior_.loads;
  }
  void prepare_preset(const ports::PresetRef& /*preset*/) override {}
  void render_frame(const core::FrameTime& /*time*/,
                    const ports::RenderTarget& /*target*/) override {
    if (!behavior_.renders) {
      throw std::runtime_error("GL: draw failed");
    }
  }
  void set_mesh_size(std::uint32_t /*width*/, std::uint32_t /*height*/) override {}
  void set_bass_reaction_percent(int /*percent*/) override {}
  void set_catch_up(bool /*allowed*/) override {}

private:
  const EngineBehavior& behavior_;
  Traced trace_;
};

class FakeRepository final : public ports::IPresetRepository {
public:
  FakeRepository(std::vector<core::PresetMetadata> presets, Events& events)
      : presets_(std::move(presets)), trace_("presets", events) {}
  std::vector<core::PresetMetadata> list_presets() override {
    return presets_;
  }
  std::optional<std::string> read_preset_text(std::string_view /*id*/) override {
    return std::nullopt;
  }

private:
  std::vector<core::PresetMetadata> presets_;
  Traced trace_;
};

std::vector<std::string>& warnings() {
  static std::vector<std::string> lines;
  return lines;
}

struct StackRig {
  Events events;
  ports::FixedClock clock{1.0 / 60.0};
  EngineBehavior projectm;
  EngineBehavior native;
  bool projectm_available = true;
  bool pick_first = true;
  shell::EngineWork work;
  EngineStack stack{[this](EngineKind kind) { return parts(kind); },
                    {.on_session =
                         [this](app::Session* session) {
                           events.push_back(session != nullptr ? "shown" : "hidden");
                         },
                     .log_warning = [](const std::string& text) { warnings().push_back(text); },
                     .native_name = "the fake engine"}};

  StackRig() {
    warnings().clear();
  }

  std::unique_ptr<ports::IVisualizerEngine> engine(std::string name,
                                                   const EngineBehavior& behavior) {
    if (!behavior.builds) {
      throw std::runtime_error("cannot create " + name);
    }
    return std::make_unique<FakeEngine>(std::move(name), events, behavior);
  }

  std::optional<EngineStackParts> parts(EngineKind kind) {
    if (kind == EngineKind::ProjectM && !projectm_available) {
      return std::nullopt;
    }
    std::vector<core::PresetMetadata> presets{shell::spectrum_bars_preset()};
    if (kind == EngineKind::ProjectM) {
      presets = {{.id = "a", .name = "A", .path = "a.milk"},
                 {.id = "b", .name = "B", .path = "b.milk"}};
    }
    EngineStackParts parts;
    parts.clock = &clock;
    parts.repository = std::make_unique<FakeRepository>(std::move(presets), events);
    if (kind == EngineKind::ProjectM) {
      parts.engine = engine("projectm", projectm);
      parts.native = engine("native", native);
    } else if (kind == EngineKind::Native) {
      parts.engine = engine("native", native);
    }
    parts.work = &work;
    parts.pick_first = pick_first;
    // The session owns this callback, so it tells when the session goes.
    parts.on_preset_broken = [trace = std::make_shared<Traced>("session", events)](
                                 const core::PresetMetadata& /*preset*/) {};
    return parts;
  }

  void tick() {
    stack.tick({0U, 64U, 64U}, 0.0);
  }
};

TEST_CASE("a stack frees the session, then the engines, then the presets",
          "[desktop][engine-stack]") {
  StackRig rig;
  rig.stack.start(EngineKind::ProjectM);
  CHECK(rig.events == Events{"+projectm", "+native", "shown"});
  rig.events.clear();
  rig.stack.stop();
  CHECK(rig.events == Events{"hidden", "-session", "-native", "-projectm", "-presets"});
  CHECK_FALSE(rig.stack.running());
  rig.events.clear();
  rig.stack.stop();
  CHECK(rig.events.empty());
}

TEST_CASE("a new stack is built only once the old one is gone", "[desktop][engine-stack]") {
  StackRig rig;
  rig.stack.start(EngineKind::ProjectM);
  rig.events.clear();
  rig.stack.start(EngineKind::Native);
  CHECK(rig.events ==
        Events{"hidden", "-session", "-native", "-projectm", "-presets", "+native", "shown"});
  CHECK(rig.stack.kind() == EngineKind::Native);
}

TEST_CASE("projectM plays when it starts", "[desktop][engine-stack]") {
  StackRig rig;
  rig.stack.start_projectm_or_native();
  CHECK(rig.stack.kind() == EngineKind::ProjectM);
  CHECK(rig.stack.shown_kind() == EngineKind::ProjectM);
  CHECK(rig.stack.presets_loaded() == 1U);
  CHECK(rig.work.preset_loads == 1U);
  CHECK(warnings().empty());
}

TEST_CASE("the native engine plays when projectM cannot start", "[desktop][engine-stack]") {
  StackRig rig;
  const std::string falling_back = "falling back from ProjectMEngine to NativeShaderEngine";
  SECTION("the engine cannot be created") {
    rig.projectm.builds = false;
    rig.stack.start_projectm_or_native();
    CHECK(rig.events == Events{"-presets", "+native", "shown"});
    CHECK(warnings() == Events{"ProjectMEngine init failed: cannot create projectm", falling_back});
  }
  SECTION("no preset loads") {
    rig.projectm.loads = false;
    rig.stack.start_projectm_or_native();
    CHECK(rig.events == Events{"+projectm", "+native", "-session", "-native", "-projectm",
                               "-presets", "+native", "shown"});
    CHECK(warnings() == Events{"ProjectMEngine could not load any preset from pack", falling_back});
  }
  SECTION("the host has nothing to build it from") {
    rig.projectm_available = false;
    rig.stack.start_projectm_or_native();
    CHECK(rig.events == Events{"+native", "shown"});
    CHECK(warnings() == Events{falling_back});
  }
  CHECK(rig.stack.kind() == EngineKind::Native);
  CHECK(rig.stack.presets_loaded() == 1U);
  CHECK(rig.stack.engine_switches() == 0U); // Nothing was on screen before.
}

TEST_CASE("projectM alone reports that it cannot start", "[desktop][engine-stack]") {
  StackRig rig;
  rig.projectm.builds = false;
  CHECK_FALSE(rig.stack.try_start_projectm());
  CHECK_FALSE(rig.stack.running());
  CHECK_THROWS_WITH(rig.stack.start(EngineKind::ProjectM), "cannot create projectm");
  CHECK_FALSE(rig.stack.running());
}

TEST_CASE("without a first pick a stack starts empty", "[desktop][engine-stack]") {
  StackRig rig;
  rig.pick_first = false;
  rig.projectm.loads = false;
  rig.stack.start_projectm_or_native();
  CHECK(rig.stack.kind() == EngineKind::ProjectM);
  CHECK(rig.stack.presets_loaded() == 0U);
}

TEST_CASE("the native engine replaces a projectM that cannot render", "[desktop][engine-stack]") {
  StackRig rig;
  rig.stack.start(EngineKind::ProjectM);
  rig.tick();
  CHECK(rig.stack.kind() == EngineKind::ProjectM);
  const std::uint64_t loaded_before = rig.stack.presets_loaded();
  rig.events.clear();
  rig.projectm.renders = false;
  rig.tick();
  CHECK(rig.events ==
        Events{"hidden", "-session", "-native", "-projectm", "-presets", "+native", "shown"});
  CHECK(warnings().back() == "falling back to the fake engine until the next start");
  CHECK(rig.stack.kind() == EngineKind::Native);
  CHECK(rig.stack.shown_kind() == EngineKind::Native);
  CHECK(rig.stack.session().stats().frames_rendered == 1U); // The frame is not lost.
  CHECK(rig.stack.engine_switches() == 1U);
  CHECK(rig.stack.presets_loaded() > loaded_before);
}

TEST_CASE("the counters go on across stacks", "[desktop][engine-stack]") {
  StackRig rig;
  rig.stack.start(EngineKind::ProjectM);
  // Spectrum bars is drawn by the other engine of the same stack.
  REQUIRE(rig.stack.engine().load_preset({"native:spectrum_bars", ""}, {}));
  CHECK(rig.stack.shown_kind() == EngineKind::Native);
  CHECK(rig.stack.kind() == EngineKind::ProjectM);
  CHECK(rig.stack.engine_switches() == 1U);
  rig.stack.stop();
  CHECK(rig.stack.engine_switches() == 1U);
  CHECK(rig.stack.presets_loaded() == 1U);

  rig.stack.start(EngineKind::ProjectM); // As after a lost GL context.
  CHECK(rig.stack.engine_switches() == 1U);
  CHECK(rig.stack.presets_loaded() == 2U);
  REQUIRE(rig.stack.engine().load_preset({"native:spectrum_bars", ""}, {}));
  CHECK(rig.stack.engine_switches() == 2U);
}

TEST_CASE("nothing runs when both engines fail", "[desktop][engine-stack]") {
  StackRig rig;
  SECTION("at startup") {
    rig.projectm.builds = false;
    SECTION("the native engine cannot be created") {
      rig.native.builds = false;
      CHECK_THROWS_WITH(rig.stack.start_projectm_or_native(), "cannot create native");
    }
    SECTION("the native engine loads nothing") {
      rig.native.loads = false;
      CHECK_THROWS_WITH(rig.stack.start_projectm_or_native(),
                        "NativeShaderEngine failed to load any built-in preset");
    }
    CHECK(rig.stack.presets_loaded() == 0U);
  }
  SECTION("while rendering") {
    rig.stack.start(EngineKind::ProjectM);
    rig.projectm.renders = false;
    rig.native.builds = false;
    CHECK_THROWS_WITH(rig.tick(), "cannot create native");
    CHECK(rig.events.back() == "-presets");
    CHECK(rig.stack.engine_switches() == 1U);
    CHECK(rig.stack.presets_loaded() >= 1U);
  }
  CHECK_FALSE(rig.stack.running());
}

TEST_CASE("a failure of the native engine alone ends the run", "[desktop][engine-stack]") {
  StackRig rig;
  rig.native.renders = false;
  rig.stack.start(EngineKind::Native);
  CHECK_THROWS_WITH(rig.tick(), "GL: draw failed");
  CHECK(rig.stack.running()); // The host can still export what is liked.
}

TEST_CASE("a stack without a GL engine runs and reports start failures",
          "[desktop][engine-stack]") {
  SECTION("runs with metering set and no engine") {
    StackRig rig;
    rig.stack.start(EngineKind::None);
    CHECK(rig.stack.running());
    CHECK(rig.stack.kind() == EngineKind::None);
    CHECK(rig.stack.shown_kind() == EngineKind::None);
    rig.tick();
    CHECK(rig.stack.session().stats().frames_rendered == 1U);
    CHECK(rig.work.preset_loads == 0U);
    CHECK(rig.stack.engine_switches() == 0U);
  }
  SECTION("throws a distinct message when build returns nullopt") {
    EngineStack stack([](EngineKind /*kind*/) { return std::nullopt; }, {.log_warning = nullptr});
    CHECK_THROWS_WITH(stack.start(EngineKind::None), "visualizer session failed to start");
    CHECK_FALSE(stack.running());
  }
  SECTION("a null log_warning hook is ignored") {
    EngineStack stack(
        [](EngineKind /*kind*/) -> std::optional<EngineStackParts> {
          throw std::runtime_error("boom");
        },
        {.log_warning = nullptr});
    CHECK_FALSE(stack.try_start_projectm());
    CHECK_FALSE(stack.running());
  }
}

TEST_CASE("a visual that cannot load is named on screen", "[desktop][engine-stack]") {
  shell::Controller controller;
  const auto report = shell::broken_visual_message(controller);
  report({.id = "a", .name = "A name", .path = "a.milk"});
  CHECK(controller.state().custom_message.find("A name") != std::string::npos);
  report({.id = "only-an-id", .name = "", .path = "b.milk"});
  CHECK(controller.state().custom_message.find("only-an-id") != std::string::npos);
}

TEST_CASE("the readout's frame rate moves by a tenth per frame", "[desktop][frame-cost]") {
  CHECK(shell::smoothed_fps(60.0, 1.0 / 30.0) == Catch::Approx(57.0));
  CHECK(shell::smoothed_fps(60.0, 0.0) == 60.0);
  CHECK(shell::smoothed_fps(60.0, 1e-9) == Catch::Approx(154.0)); // At most 1000 fps counts.
}

TEST_CASE("the About links open their page or say why not", "[desktop][about]") {
  static std::string opened;
  opened.clear();
  shell::Controller controller;
  const auto works = [](const char* url) {
    opened = url;
    return true;
  };
  shell::open_about_page(controller, shell::HostRequest::Quit, works);
  CHECK(opened.empty());
  shell::open_about_page(controller, shell::HostRequest::OpenSourceCode, works);
  CHECK(opened == ui::kSourceUrl);
  shell::open_about_page(controller, shell::HostRequest::OpenPrivacyPolicy, works);
  CHECK(opened == ui::kPrivacyPolicyUrl);
  CHECK(controller.state().custom_message.empty());
  shell::open_about_page(controller, shell::HostRequest::OpenSourceCode,
                         [](const char* /*url*/) { return false; });
  CHECK(controller.state().custom_message == "Could not open a browser");
}

} // namespace
} // namespace spectrae
