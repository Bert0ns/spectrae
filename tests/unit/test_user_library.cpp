#include "app/session.hpp"
#include "app/user_library.hpp"
#include "ports/i_clock.hpp"
#include "ports/i_preset_repository.hpp"

#include "contract/null_visualizer_engine.hpp"

#include <catch2/catch_test_macros.hpp>

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace spectrae {
namespace {

// Records what is saved, or fails every save.
class RecordingRepository final : public ports::IPresetRepository {
public:
  std::vector<core::PresetMetadata> list_presets() override {
    return {{.id = "a", .name = "A", .path = "a.milk"},
            {.id = "b", .name = "B", .path = "b.milk"},
            {.id = "c", .name = "C", .path = "c.milk"}};
  }
  std::optional<std::string> read_preset_text(std::string_view /*id*/) override {
    return std::nullopt;
  }
  bool save_preference(std::string_view id, bool favorite, bool banned) override {
    saves.push_back(
        {{.id = std::string(id), .name = "", .path = "", .favorite = favorite, .banned = banned}});
    return !fails;
  }
  bool save_preferences(std::span<const core::PresetMetadata> presets) override {
    saves.emplace_back(presets.begin(), presets.end());
    return !fails;
  }
  bool save_thumbnail(std::string_view id, std::string_view thumbnail) override {
    thumbnails.emplace_back(id, thumbnail);
    return !fails;
  }

  bool fails = false;
  std::vector<std::vector<core::PresetMetadata>> saves; // One entry per call.
  std::vector<std::pair<std::string, std::string>> thumbnails;
};

struct Rig {
  ports::FixedClock clock{1.0};
  contract::NullVisualizerEngine engine;
  RecordingRepository repository;
  app::Session session{clock, nullptr, &engine, &repository};
  app::UserLibrary& library = session.library();
};

TEST_CASE("UserLibrary changes the catalog that Director plays", "[app][library]") {
  Rig rig;
  CHECK(&rig.library.catalog() == &rig.session.director().catalog());
  REQUIRE(rig.library.catalog().size() == 3U);
  REQUIRE(rig.library.hide(std::vector<std::string>{"a", "c"}));
  REQUIRE(rig.session.director().next_preset());
  CHECK(rig.session.director().current_preset()->id == "b");
}

TEST_CASE("UserLibrary likes a set with one save", "[app][library]") {
  Rig rig;
  REQUIRE(rig.library.like(std::vector<std::string>{"a", "b"}));
  REQUIRE(rig.repository.saves.size() == 1U);
  REQUIRE(rig.repository.saves[0].size() == 2U);
  CHECK(rig.repository.saves[0][0].favorite);
  CHECK(rig.repository.saves[0][1].favorite);
  CHECK(rig.library.liked_count() == 2U);

  // The known ones are still liked and saved.
  CHECK_FALSE(rig.library.like(std::vector<std::string>{"missing", "c"}));
  REQUIRE(rig.repository.saves.size() == 2U);
  CHECK(rig.repository.saves[1].size() == 1U);
  CHECK(rig.library.liked_count() == 3U);

  CHECK(rig.library.like({}));
  CHECK_FALSE(rig.library.like(std::vector<std::string>{"missing"}));
  CHECK(rig.repository.saves.size() == 2U);
}

TEST_CASE("UserLibrary reports a failed save and keeps the change", "[app][library]") {
  Rig rig;
  REQUIRE(rig.session.director().select_preset("a"));
  rig.repository.fails = true;
  const std::vector<std::string> ids{"a"};
  CHECK_FALSE(rig.library.like(ids));
  CHECK(rig.library.liked_count() == 1U);
  CHECK_FALSE(rig.library.hide(ids));
  CHECK(rig.library.hidden_count() == 1U);
  CHECK(rig.session.director().current_preset()->id != "a");
  CHECK_FALSE(rig.library.unhide("a"));
  CHECK(rig.library.hidden_count() == 0U);
  CHECK_FALSE(rig.library.hide(ids));
  CHECK_FALSE(rig.library.unhide_all());
  CHECK(rig.library.hidden_count() == 0U);
}

TEST_CASE("UserLibrary adds only the imports the catalog does not have", "[app][library]") {
  const std::vector<core::PresetMetadata> imported{
      {.id = "a", .name = "Other", .path = "other.milk"},
      {.id = "new", .name = "New", .path = "new.milk", .imported = true}};
  ports::FixedClock clock(1.0);
  RecordingRepository repository;
  app::Session session(clock, nullptr, nullptr, &repository);
  REQUIRE(session.library().set_favorite("a", true));
  session.library().add_imported(imported);
  const core::PresetCatalog& catalog = session.library().catalog();
  CHECK(catalog.size() == 4U);
  CHECK(catalog.find("a")->name == "A");
  CHECK(catalog.find("a")->favorite);
  CHECK(session.director().select_preset("new"));

  Rig rig; // Its engine cannot play MilkDrop presets.
  rig.library.add_imported(imported);
  CHECK(rig.library.catalog().size() == 3U);
}

TEST_CASE("UserLibrary stores the thumbnail of a known preset", "[app][library]") {
  Rig rig;
  REQUIRE(rig.library.set_preset_thumbnail("b", "b.png"));
  CHECK(rig.library.catalog().find("b")->thumbnail == "b.png");
  CHECK(rig.repository.thumbnails ==
        std::vector<std::pair<std::string, std::string>>{{"b", "b.png"}});
  CHECK_FALSE(rig.library.set_preset_thumbnail("missing", "x.png"));
  CHECK(rig.repository.thumbnails.size() == 1U);
}

} // namespace
} // namespace spectrae
