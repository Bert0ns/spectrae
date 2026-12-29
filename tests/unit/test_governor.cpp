#include "app/adaptive_resolution_governor.hpp"
#include "core/user_settings.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>
#include <vector>

namespace spectrae {
namespace {

TEST_CASE("AdaptiveResolutionGovernor computes exact p95 over a rolling 60-frame window",
          "[app][governor]") {
  app::GovernorConfig cfg;
  cfg.min_scale = 1.00F;
  cfg.max_scale = 1.00F;
  app::AdaptiveResolutionGovernor governor(cfg);
  for (int i = 1; i <= 60; ++i) {
    governor.observe(static_cast<float>(i));
  }
  // 95th percentile of 1..60 is the 57th value (57.0).
  REQUIRE(governor.current().p95_ms == Catch::Approx(57.0F));

  // Pushing 60 frames of 8.0 ms evicts all older values.
  for (int i = 0; i < 60; ++i) {
    governor.observe(8.0F);
  }
  REQUIRE(governor.current().p95_ms == Catch::Approx(8.0F));
}

TEST_CASE("AdaptiveResolutionGovernor steps down under sustained load and clamps at min_scale",
          "[app][governor]") {
  app::GovernorConfig cfg;
  cfg.down_hold_frames = 10;
  cfg.cooldown_frames = 5;
  app::AdaptiveResolutionGovernor governor(cfg);

  REQUIRE(governor.current().scale == Catch::Approx(1.00F));
  REQUIRE(governor.current().mesh_tier == app::MeshTier::High);
  REQUIRE(governor.current().mesh_w == 48U);
  REQUIRE(governor.current().mesh_h == 36U);

  // 9 frames over watermark is not enough to trigger a step down.
  for (int i = 0; i < 9; ++i) {
    governor.observe(18.0F);
  }
  REQUIRE(governor.current().scale == Catch::Approx(1.00F));

  // 10th frame triggers step down to 0.875 and Medium mesh.
  governor.observe(18.0F);
  REQUIRE(governor.current().scale == Catch::Approx(0.875F));
  REQUIRE(governor.current().mesh_tier == app::MeshTier::Medium);
  REQUIRE(governor.current().mesh_w == 36U);
  REQUIRE(governor.current().mesh_h == 27U);

  // Sustained load eventually reaches min_scale (0.50) and Low mesh, then clamps.
  for (int i = 0; i < 200; ++i) {
    governor.observe(22.0F);
  }
  REQUIRE(governor.current().scale == Catch::Approx(0.50F));
  REQUIRE(governor.current().mesh_tier == app::MeshTier::Low);
  REQUIRE(governor.current().mesh_w == 24U);
  REQUIRE(governor.current().mesh_h == 18U);
}

TEST_CASE("AdaptiveResolutionGovernor steps up slowly after recovery and clamps at max_scale",
          "[app][governor]") {
  app::GovernorConfig cfg;
  cfg.down_hold_frames = 5;
  cfg.up_hold_frames = 20;
  cfg.cooldown_frames = 5;
  app::AdaptiveResolutionGovernor governor(cfg);

  // Force down to 0.50.
  for (int i = 0; i < 120; ++i) {
    governor.observe(20.0F);
  }
  REQUIRE(governor.current().scale == Catch::Approx(0.50F));

  // Recover with 6.0 ms frames; window must flush first, then step up gradually to 1.0.
  for (int i = 0; i < 400; ++i) {
    governor.observe(6.0F);
  }
  REQUIRE(governor.current().scale == Catch::Approx(1.00F));
  REQUIRE(governor.current().mesh_tier == app::MeshTier::High);
}

TEST_CASE("AdaptiveResolutionGovernor does not oscillate inside the hysteresis band",
          "[app][governor]") {
  app::GovernorConfig cfg;
  cfg.low_watermark_ms = 11.5F;
  cfg.high_watermark_ms = 15.0F;
  cfg.down_hold_frames = 10;
  cfg.up_hold_frames = 10;
  cfg.cooldown_frames = 5;
  app::AdaptiveResolutionGovernor governor(cfg);

  // Step down once to 0.875 so both directions are possible.
  for (int i = 0; i < 10; ++i) {
    governor.observe(18.0F);
  }
  REQUIRE(governor.current().scale == Catch::Approx(0.875F));

  // Feed borderline frame times inside [11.5, 15.0] for 300 frames: scale must never flip.
  for (int i = 0; i < 300; ++i) {
    const float borderline = (i % 2 == 0) ? 12.0F : 14.5F;
    const auto decision = governor.observe(borderline);
    REQUIRE(decision.scale == Catch::Approx(0.875F));
  }
}

TEST_CASE("AdaptiveResolutionGovernor rounds internal dimensions to even values >= 64",
          "[app][governor]") {
  app::GovernorConfig cfg;
  cfg.down_hold_frames = 1;
  cfg.cooldown_frames = 0;
  app::AdaptiveResolutionGovernor governor(cfg);

  const auto full = governor.compute_internal_dimensions(1920, 1080);
  REQUIRE(full.width == 1920U);
  REQUIRE(full.height == 1080U);

  const auto odd = governor.compute_internal_dimensions(129, 131);
  REQUIRE(odd.width == 128U);
  REQUIRE(odd.height == 130U);
  REQUIRE(odd.width % 2 == 0U);
  REQUIRE(odd.height % 2 == 0U);

  const auto tiny = governor.compute_internal_dimensions(32, 16);
  REQUIRE(tiny.width == 32U);
  REQUIRE(tiny.height == 16U);

  const auto empty = governor.compute_internal_dimensions(0, 0);
  REQUIRE(empty.width == 0U);
  REQUIRE(empty.height == 0U);

  // Step down to 0.50x.
  for (int i = 0; i < 10; ++i) {
    governor.observe(25.0F);
  }
  REQUIRE(governor.current().scale == Catch::Approx(0.50F));
  const auto half = governor.compute_internal_dimensions(1920, 1080);
  REQUIRE(half.width == 960U);
  REQUIRE(half.height == 540U);

  // Non-finite and negative inputs are skipped rather than poisoning p95.
  governor.reset();
  governor.observe(12.0F);
  governor.observe(std::numeric_limits<float>::quiet_NaN());
  governor.observe(std::numeric_limits<float>::infinity());
  governor.observe(-std::numeric_limits<float>::infinity());
  governor.observe(-5.0F);
  REQUIRE(std::isfinite(governor.current().p95_ms));
  REQUIRE(governor.current().p95_ms == Catch::Approx(12.0F));
}

TEST_CASE("AdaptiveResolutionGovernor prevents oscillation under quadratic pixel fill-rate",
          "[app][governor]") {
  app::GovernorConfig cfg;
  cfg.low_watermark_ms = 11.5F;
  cfg.high_watermark_ms = 15.0F;
  cfg.down_hold_frames = 5;
  cfg.up_hold_frames = 10;
  cfg.cooldown_frames = 3;
  app::AdaptiveResolutionGovernor governor(cfg);

  // At base_ms = 20.0: 1.0 -> 20ms (>15), 0.875 -> 15.3125ms (>15), 0.75 -> 11.25ms (<11.5).
  // Projected load at 0.875 is 15.3125ms >= 15.0ms, so governor must settle at 0.75 without
  // bouncing.
  const float base_ms = 20.0F;
  for (int i = 0; i < 120; ++i) {
    const float scale = governor.current().scale;
    governor.observe(base_ms * scale * scale);
  }
  REQUIRE(governor.current().scale == Catch::Approx(0.75F));

  for (int i = 0; i < 500; ++i) {
    const float scale = governor.current().scale;
    const auto decision = governor.observe(base_ms * scale * scale);
    REQUIRE(decision.scale == Catch::Approx(0.75F));
  }

  // When GPU load drops so projected load at higher scales fits under high_watermark_ms, recover.
  for (int i = 0; i < 300; ++i) {
    const float scale = governor.current().scale;
    governor.observe(8.0F * scale * scale);
  }
  REQUIRE(governor.current().scale == Catch::Approx(1.00F));
}

TEST_CASE("AdaptiveResolutionGovernor climbs to the highest scale with headroom in one change",
          "[app][governor]") {
  app::GovernorConfig cfg;
  cfg.initial_scale = 0.50F;
  // The scales seen while the load, `base_ms` at full scale, follows the pixel count.
  const auto climb = [&](float base_ms) {
    app::AdaptiveResolutionGovernor governor(cfg);
    std::vector<float> scales{governor.current().scale};
    for (int i = 0; i < 1000; ++i) {
      const float scale = scales.back();
      const float next = governor.observe(base_ms * scale * scale).scale;
      if (next != scale) {
        scales.push_back(next);
      }
    }
    return scales;
  };
  CHECK(climb(8.0F) == std::vector<float>{0.50F, 1.00F});
  // 1.0 would take 18 ms, over the 15 ms watermark; 0.875 takes 13.8 ms.
  CHECK(climb(18.0F) == std::vector<float>{0.50F, 0.875F});
  CHECK(climb(40.0F) == std::vector<float>{0.50F}); // 0.625 would take 15.6 ms.
}

TEST_CASE("AdaptiveResolutionGovernor starts and resets at the configured initial scale",
          "[app][governor]") {
  app::GovernorConfig cfg;
  cfg.initial_scale = 0.70F; // Rounds down to the 0.625 step.
  cfg.up_hold_frames = 5;
  cfg.cooldown_frames = 0;
  app::AdaptiveResolutionGovernor governor(cfg);
  REQUIRE(governor.current().scale == Catch::Approx(0.625F));
  REQUIRE(governor.compute_internal_dimensions(1968, 2184).width == 1230U);

  // Headroom still raises it toward max_scale.
  for (int i = 0; i < 5; ++i) {
    governor.observe(2.0F);
  }
  REQUIRE(governor.current().scale == Catch::Approx(1.00F));
  governor.reset();
  REQUIRE(governor.current().scale == Catch::Approx(0.625F));

  // Clamped to [min_scale, max_scale]; NaN keeps the default (max_scale).
  cfg.initial_scale = 0.1F;
  REQUIRE(app::AdaptiveResolutionGovernor(cfg).current().scale == Catch::Approx(0.50F));
  cfg.min_scale = 0.75F;
  REQUIRE(app::AdaptiveResolutionGovernor(cfg).current().scale == Catch::Approx(0.75F));
  cfg.initial_scale = std::numeric_limits<float>::quiet_NaN();
  REQUIRE(app::AdaptiveResolutionGovernor(cfg).current().scale == Catch::Approx(1.00F));
}

TEST_CASE("A governor hold resets its sample window and still measures catch-up",
          "[app][governor][crossfade]") {
  app::GovernorConfig config;
  config.down_hold_frames = 1;
  app::AdaptiveResolutionGovernor governor(config);
  governor.observe(4.0F);
  REQUIRE(governor.set_scale_held(true));
  CHECK(governor.current().p95_ms == 0.0F);
  CHECK(governor.observe(18.0F).scale == 1.0F);
  CHECK_FALSE(governor.catch_up());
  CHECK_FALSE(governor.set_scale_held(true));
  CHECK(governor.current().p95_ms == 18.0F);

  REQUIRE(governor.set_scale_held(false));
  CHECK_FALSE(governor.set_scale_held(false));
  CHECK(governor.observe(4.0F).p95_ms == 4.0F);
  CHECK(governor.catch_up());

  REQUIRE(governor.set_scale_held(true));
  governor.reset();
  CHECK(governor.observe(18.0F).scale == 0.875F);
}

TEST_CASE("initial_scale_for_output caps dense outputs near a 1280x720 pixel budget",
          "[app][governor]") {
  REQUIRE(app::initial_scale_for_output(1920, 1080) == 1.0F);
  REQUIRE(app::initial_scale_for_output(1280, 720) == 1.0F);
  REQUIRE(app::initial_scale_for_output(0, 0) == 1.0F);

  // SM-F966B main display: 4.3 MP starts at the 0.5 step, about 1.07 MP rendered.
  const float fold = app::initial_scale_for_output(1968, 2184);
  REQUIRE(fold == Catch::Approx(std::sqrt(1280.0 * 720.0 / (1968.0 * 2184.0))));
  app::GovernorConfig cfg;
  cfg.initial_scale = fold;
  const app::AdaptiveResolutionGovernor governor(cfg);
  REQUIRE(governor.current().scale == Catch::Approx(0.50F));
  const app::Dimensions dims = governor.compute_internal_dimensions(1968, 2184);
  REQUIRE(static_cast<double>(dims.width) * dims.height <= 1.1e6);

  // 2560x1440: sqrt(921600 / 3686400) = 0.5.
  REQUIRE(app::initial_scale_for_output(2560, 1440) == Catch::Approx(0.5F));
}

TEST_CASE("A 30 fps limit does not lower the scale of frames that fit its longer frame time",
          "[app][governor]") {
  const auto scale_after = [](int limit, float frame_ms) {
    app::AdaptiveResolutionGovernor governor;
    governor.set_frame_limit_fps(limit);
    for (int i = 0; i < 600; ++i) {
      governor.observe(frame_ms);
    }
    return governor.current().scale;
  };
  // A GPU that lowers its clocks takes longer for the same frame.
  CHECK(scale_after(30, 25.0F) == 1.0F);
  CHECK(scale_after(60, 25.0F) < 1.0F);
  CHECK(scale_after(0, 25.0F) < 1.0F);
  CHECK(scale_after(30, 32.0F) < 1.0F);
  CHECK(scale_after(60, 14.5F) == 1.0F);

  // The scale rises no further than without a limit, and lifting the limit brings the old rule
  // back.
  app::GovernorConfig config;
  config.initial_scale = 0.5F;
  app::AdaptiveResolutionGovernor governor(config);
  governor.set_frame_limit_fps(30);
  for (int i = 0; i < 600; ++i) {
    governor.observe(14.0F);
  }
  CHECK(governor.current().scale == 0.5F);
  app::AdaptiveResolutionGovernor lifted;
  lifted.set_frame_limit_fps(30);
  lifted.set_frame_limit_fps(0);
  for (int i = 0; i < 60; ++i) {
    lifted.observe(25.0F);
  }
  CHECK(lifted.current().scale < 1.0F);
}

TEST_CASE("A limit of 60 fps or more leaves the frame budget as without a limit",
          "[app][governor]") {
  // 120 and 180 fps have 8.3 and 5.6 ms a frame. A budget that tight would lower the scale of
  // frames that run fine without a limit, also on a display slower than the limit.
  for (const int limit : core::kFrameLimits) {
    if (limit != 0 && limit < 60) {
      continue;
    }
    CAPTURE(limit);
    const auto scale_after = [limit](float frame_ms) {
      app::AdaptiveResolutionGovernor governor;
      governor.set_frame_limit_fps(limit);
      for (int i = 0; i < 600; ++i) {
        governor.observe(frame_ms);
      }
      return governor.current().scale;
    };
    CHECK(scale_after(14.5F) == 1.0F);
    CHECK(scale_after(16.0F) < 1.0F);
  }
}

TEST_CASE("The governor lets frames catch up only while they can afford it", "[app][governor]") {
  const auto feed = [](app::AdaptiveResolutionGovernor& governor, float frame_ms, int frames) {
    for (int i = 0; i < frames; ++i) {
      governor.observe(frame_ms);
    }
  };
  app::AdaptiveResolutionGovernor governor;
  CHECK(governor.catch_up());
  // Frames that miss 60 fps because of their cost would only cost more.
  feed(governor, 17.0F, 1);
  CHECK_FALSE(governor.catch_up());
  // Neither do frames that would miss it with a second step.
  feed(governor, 9.0F, 120);
  CHECK_FALSE(governor.catch_up());
  feed(governor, 6.0F, 120);
  CHECK(governor.catch_up());

  // With a limit of 30 fps the scale goes down first, and one step is what is left when that does
  // not help.
  app::AdaptiveResolutionGovernor limited;
  limited.set_frame_limit_fps(30);
  feed(limited, 40.0F, 60);
  CHECK(limited.current().scale < 1.0F);
  CHECK(limited.catch_up());
  feed(limited, 40.0F, 300);
  CHECK(limited.current().scale == 0.5F);
  CHECK_FALSE(limited.catch_up());
  // Half of that cost comes from running half of the steps, so it is no reason to try again.
  feed(limited, 20.0F, 300);
  CHECK_FALSE(limited.catch_up());
  feed(limited, 12.0F, 120);
  CHECK(limited.catch_up());
}

} // namespace
} // namespace spectrae
