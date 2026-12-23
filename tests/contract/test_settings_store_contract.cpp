#include "adapters/settings_json/settings_json_store.hpp"
#include "core/json.hpp"
#include "core/user_settings.hpp"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <system_error>
#include <variant>

namespace spectrae {
namespace {

using adapters::settings_json::SettingsJsonStore;
using core::UserSettings;

struct TempDir {
  std::filesystem::path path;

  TempDir() {
    static std::atomic<unsigned> counter{0};
    path = std::filesystem::temp_directory_path() /
           ("spectrae_settings_test_" + std::to_string(std::random_device{}()) + "_" +
            std::to_string(counter.fetch_add(1)));
    std::filesystem::create_directories(path);
  }
  ~TempDir() {
    std::error_code ec;
    std::filesystem::remove_all(path, ec);
  }
  TempDir(const TempDir&) = delete;
  TempDir& operator=(const TempDir&) = delete;
};

void write_text(const std::filesystem::path& path, const std::string& text) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out << text;
  out.close();
  REQUIRE(out.good());
}

std::string read_text(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  REQUIRE(in.is_open());
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

// Every field differs from its default.
UserSettings changed_settings() {
  return {.pool = core::PlaybackPool::Wild,
          .auto_advance_seconds = 300,
          .bass_reaction_percent = 150,
          .skip_flashing = true,
          .keep_screen_clean = true,
          .output_device = "{0.0.0}.\"Caf\xC3\xA9\" \\ 2",
          .show_performance = true,
          .vsync = false,
          .frame_limit_fps = 30,
          .photosensitivity_accepted = true,
          .first_run_done = true,
          .open_on_spectrum_bars = true};
}

TEST_CASE("Settings store round trip", "[contract][settings]") {
  TempDir tmp;
  const std::filesystem::path path = tmp.path / "nested" / "settings.json";
  REQUIRE(SettingsJsonStore(path).save(changed_settings()));
  CHECK(SettingsJsonStore(path).load() == changed_settings());
  CHECK(read_text(path).find("\"version\": 1") != std::string::npos);
  CHECK_FALSE(std::filesystem::exists(tmp.path / "nested" / "settings.json.tmp"));

  for (const auto pool :
       {core::PlaybackPool::Everything, core::PlaybackPool::Liked, core::PlaybackPool::Calm,
        core::PlaybackPool::Flow, core::PlaybackPool::Wild}) {
    UserSettings settings;
    settings.pool = pool;
    REQUIRE(SettingsJsonStore(path).save(settings));
    CHECK(SettingsJsonStore(path).load() == settings);
  }
}

TEST_CASE("Settings store without a file gives the defaults", "[contract][settings]") {
  TempDir tmp;
  const std::filesystem::path path = tmp.path / "settings.json";
  const UserSettings settings = SettingsJsonStore(path).load();
  CHECK(settings == UserSettings{});
  CHECK(settings.pool == core::PlaybackPool::Everything);
  CHECK(settings.auto_advance_seconds == 20);
  CHECK(settings.bass_reaction_percent == 100);
  CHECK(settings.vsync);
  CHECK(settings.frame_limit_fps == 0);
  CHECK_FALSE(settings.open_on_spectrum_bars);
  CHECK_FALSE(settings.photosensitivity_accepted);
  CHECK_FALSE(std::filesystem::exists(path)); // Loading never writes.
}

TEST_CASE("Settings store reads the Spectrum style of older versions once",
          "[contract][settings][spectrum]") {
  TempDir tmp;
  const std::filesystem::path path = tmp.path / "settings.json";
  write_text(path, R"({"version": 1, "pool": "calm", "style": "spectrum"})");
  UserSettings settings = SettingsJsonStore(path).load();
  CHECK(settings.pool == core::PlaybackPool::Calm);
  CHECK(settings.open_on_spectrum_bars);

  // A save before the host acted on it keeps it for the next start; one after drops the key.
  REQUIRE(SettingsJsonStore(path).save(settings));
  CHECK(SettingsJsonStore(path).load().open_on_spectrum_bars);
  settings.open_on_spectrum_bars = false;
  REQUIRE(SettingsJsonStore(path).save(settings));
  CHECK(read_text(path).find("style") == std::string::npos);
  CHECK(SettingsJsonStore(path).load() == settings);

  for (const std::string style : {"\"milkdrop\"", "\"other\"", "1", "null"}) {
    CAPTURE(style);
    write_text(path, R"({"version": 1, "style": )" + style + "}");
    CHECK(SettingsJsonStore(path).load() == UserSettings{});
  }
}

TEST_CASE("Settings store moves a corrupt file aside", "[contract][settings]") {
  TempDir tmp;
  const std::filesystem::path path = tmp.path / "settings.json";
  const std::filesystem::path bad = tmp.path / "settings.json.bad";
  for (const std::string corrupt : {"{\"pool\": \"calm\", ", "[1, 2]", ""}) {
    CAPTURE(corrupt);
    write_text(path, corrupt);
    SettingsJsonStore store(path);
    CHECK(store.load() == UserSettings{});
    CHECK_FALSE(std::filesystem::exists(path));
    CHECK(read_text(bad) == corrupt);
    REQUIRE(store.save(changed_settings()));
    CHECK(store.load() == changed_settings());
    CHECK(read_text(bad) == corrupt);
  }
}

TEST_CASE("Settings store never overwrites a corrupt file it cannot move", "[contract][settings]") {
  TempDir tmp;
  const std::filesystem::path path = tmp.path / "settings.json";
  std::filesystem::create_directories(tmp.path / "settings.json.bad" / "in_the_way");
  write_text(path, "{oops");
  SettingsJsonStore store(path);
  CHECK(store.load() == UserSettings{});
  CHECK_FALSE(store.save(changed_settings()));
  CHECK(read_text(path) == "{oops");
}

TEST_CASE("Settings store loads a 0.3.0 file and drops its sound source", "[contract][settings]") {
  TempDir tmp;
  const std::filesystem::path path = tmp.path / "settings.json";
  write_text(path, R"({"version": 1, "audio_source": "microphone", "output_device": "14",
    "first_run_done": true})");
  SettingsJsonStore store(path);
  UserSettings expected;
  expected.output_device = "14";
  expected.first_run_done = true;
  CHECK(store.load() == expected);
  REQUIRE(store.save(store.load()));
  CHECK(read_text(path).find("audio_source") == std::string::npos);
  CHECK(store.load() == expected);
}

TEST_CASE("Settings store replaces invalid fields one by one", "[contract][settings]") {
  TempDir tmp;
  const std::filesystem::path path = tmp.path / "settings.json";
  SettingsJsonStore store(path);

  write_text(path, R"({"version": 1, "pool": "party", "auto_advance_seconds": 4,
    "bass_reaction_percent": 201, "skip_flashing": "yes", "keep_screen_clean": true,
    "style": 3, "audio_source": "demo", "output_device": null, "first_run_done": true})");
  UserSettings expected;
  expected.keep_screen_clean = true;
  expected.first_run_done = true;
  CHECK(store.load() == expected);

  for (const char* number : {"3601", "-1", "20.5", "1e300", "\"60\""}) {
    CAPTURE(number);
    write_text(path, std::string("{\"auto_advance_seconds\": ") + number + "}");
    CHECK(store.load().auto_advance_seconds == 20);
  }

  write_text(path, R"({"auto_advance_seconds": 5, "bass_reaction_percent": 0})");
  CHECK(store.load().auto_advance_seconds == 5);
  CHECK(store.load().bass_reaction_percent == 0);
  write_text(path, R"({"auto_advance_seconds": 3600, "bass_reaction_percent": 200})");
  CHECK(store.load().auto_advance_seconds == 3600);
  CHECK(store.load().bass_reaction_percent == 200);

  UserSettings out_of_range;
  out_of_range.auto_advance_seconds = 0;
  out_of_range.bass_reaction_percent = 1000;
  REQUIRE(store.save(out_of_range));
  CHECK(store.load() == UserSettings{});
}

TEST_CASE("Settings store keeps unknown fields", "[contract][settings]") {
  TempDir tmp;
  const std::filesystem::path path = tmp.path / "settings.json";
  write_text(path, R"({"future": {"list": [1, 0.25, "x", null]}, "pool": "calm", "pool": "flow",
                      "note": "kept"})");
  SettingsJsonStore store(path);
  CHECK(store.load().pool == core::PlaybackPool::Flow);
  REQUIRE(store.save(changed_settings()));
  CHECK(store.load() == changed_settings());

  const auto json = core::parse_json(read_text(path));
  REQUIRE(json.has_value());
  const auto& root = std::get<core::JsonObject>(json->data);
  CHECK(root.size() == 15U); // 12 settings, the version, and the two unknown fields.
  REQUIRE(core::find_field(root, "future") != nullptr);
  CHECK(core::write_json(*core::find_field(root, "future")) ==
        core::write_json(*core::parse_json(R"({"list": [1, 0.25, "x", null]})")));
  REQUIRE(core::find_field(root, "note") != nullptr);
  CHECK(std::get<std::string>(core::find_field(root, "note")->data) == "kept");
}

TEST_CASE("Settings store leaves a newer version alone", "[contract][settings]") {
  TempDir tmp;
  const std::filesystem::path path = tmp.path / "settings.json";
  const std::string newer = R"({"version": 2, "pool": "calm"})";
  write_text(path, newer);
  SettingsJsonStore store(path);
  CHECK(store.load() == UserSettings{});
  CHECK_FALSE(store.save(changed_settings()));
  CHECK(read_text(path) == newer);
}

TEST_CASE("A failed write leaves the old settings intact", "[contract][settings]") {
  TempDir tmp;
  const std::filesystem::path path = tmp.path / "settings.json";
  SettingsJsonStore store(path);
  REQUIRE(store.save(changed_settings()));
  const std::string before = read_text(path);

  std::filesystem::create_directory(tmp.path / "settings.json.tmp"); // Blocks the temp file.
  CHECK_FALSE(store.save(UserSettings{}));
  CHECK(read_text(path) == before);
  CHECK(store.load() == changed_settings());

  // A directory where the file should be cannot be read or replaced.
  SettingsJsonStore blocked(tmp.path);
  CHECK(blocked.load() == UserSettings{});
  CHECK_FALSE(blocked.save(UserSettings{}));
}

TEST_CASE("Settings store reads the frame limit and v-sync, or their defaults",
          "[contract][settings]") {
  TempDir tmp;
  const std::filesystem::path path = tmp.path / "settings.json";
  SettingsJsonStore store(path);
  for (const int limit : core::kFrameLimits) {
    write_text(path, "{\"version\": 1, \"vsync\": false, \"frame_limit_fps\": " +
                         std::to_string(limit) + "}");
    CHECK(store.load().frame_limit_fps == limit);
    CHECK_FALSE(store.load().vsync);
  }
  for (const char* bad : {"1", "-30", "59.5", "90", "240", "\"60\"", "null", "1e300"}) {
    CAPTURE(bad);
    write_text(path, std::string("{\"vsync\": 0, \"frame_limit_fps\": ") + bad + "}");
    CHECK(store.load() == UserSettings{});
  }
}

} // namespace
} // namespace spectrae
