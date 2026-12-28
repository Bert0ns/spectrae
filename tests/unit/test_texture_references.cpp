#include "core/texture_references.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <string_view>
#include <vector>

namespace spectrae::core {
namespace {

using Names = std::vector<std::string>;

TEST_CASE("texture references are sorted, lowercase, and listed once", "[core][textures]") {
  CHECK(extract_texture_references("warp_1=`ret = tex2D(sampler_Worms, uv).xyz\n"
                                   "comp_1=`ret = tex2D(SAMPLER_clouds2, uv).xyz\n"
                                   "comp_2=`ret += tex2D(sampler_worms, uv).xyz;") ==
        Names{"clouds2", "worms"});
}

TEST_CASE("texture references drop one filter and wrap prefix", "[core][textures]") {
  for (const std::string_view prefix : {"fw_", "fc_", "pw_", "pc_", "FW_"}) {
    CAPTURE(prefix);
    CHECK(extract_texture_references("sampler_" + std::string(prefix) + "clouds") ==
          Names{"clouds"});
  }
  CHECK(extract_texture_references("sampler_fw_pc_clouds") == Names{"pc_clouds"});
  CHECK(extract_texture_references("sampler_xw_clouds") == Names{"xw_clouds"});
  CHECK(extract_texture_references("sampler_fw_") == Names{"fw_"});
}

TEST_CASE("texture references leave out the engine's own textures", "[core][textures]") {
  for (const std::string_view name :
       {"main", "blur1", "blur2", "blur3", "noise_lq", "noise_lq_lite", "noise_mq", "noise_hq",
        "noisevol_lq", "noisevol_hq", "rand00", "rand01", "rand02", "rand03"}) {
    CAPTURE(name);
    CHECK(extract_texture_references("sampler_" + std::string(name)).empty());
    CHECK(extract_texture_references("sampler_fc_" + std::string(name)).empty());
  }
  CHECK(extract_texture_references("sampler_main2 sampler_rand00_smalltiled") ==
        Names{"main2", "rand00_smalltiled"});
}

TEST_CASE("texture references need a whole sampler name", "[core][textures]") {
  CHECK(extract_texture_references("").empty());
  CHECK(extract_texture_references("sampler").empty());
  CHECK(extract_texture_references("sampler_").empty());
  CHECK(extract_texture_references("tex2D(sampler_, uv)").empty());
  CHECK(extract_texture_references("mysampler_clouds _sampler_clouds 2sampler_clouds").empty());
  CHECK(extract_texture_references("sampler_sampler_clouds") == Names{"sampler_clouds"});
}

TEST_CASE("texture references survive bytes that are not text", "[core][textures]") {
  using namespace std::string_view_literals;
  CHECK(extract_texture_references("\xFF\0sampler_clouds\xE9\0"sv) == Names{"clouds"});
}

} // namespace
} // namespace spectrae::core
