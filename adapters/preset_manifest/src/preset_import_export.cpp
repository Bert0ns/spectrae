#include "adapters/preset_manifest/preset_import_export.hpp"

#include "core/json.hpp"

#include <miniz.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <future>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#if !defined(_WIN32)
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#endif

namespace spectrae::adapters::preset_manifest {
namespace {

namespace fs = std::filesystem;

using core::find_field;
using core::json_escape;
using core::JsonArray;
using core::JsonObject;
using core::JsonValue;
using core::parse_json;

// ---------------------------------------------------------------------------
// Pure C++20 SHA-256 (FIPS 180-4)
// ---------------------------------------------------------------------------

constexpr std::array<std::uint32_t, 64> kSha256K = {
    0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U, 0x3956c25bU, 0x59f111f1U, 0x923f82a4U,
    0xab1c5ed5U, 0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U, 0x72be5d74U, 0x80deb1feU,
    0x9bdc06a7U, 0xc19bf174U, 0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU, 0x2de92c6fU,
    0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU, 0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U,
    0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U, 0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU,
    0x53380d13U, 0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U, 0xa2bfe8a1U, 0xa81a664bU,
    0xc24b8b70U, 0xc76c51a3U, 0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U, 0x19a4c116U,
    0x1e376c08U, 0x2748774cU, 0x34b0bcb5U, 0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
    0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U, 0x90befffaU, 0xa4506cebU, 0xbef9a3f7U,
    0xc67178f2U,
};

constexpr std::uint32_t rotr(std::uint32_t x, unsigned n) noexcept {
  return (x >> n) | (x << (32U - n));
}

void sha256_transform(std::array<std::uint32_t, 8>& state, const std::uint8_t block[64]) noexcept {
  std::uint32_t w[64];
  for (int i = 0; i < 16; ++i) {
    w[i] = (static_cast<std::uint32_t>(block[i * 4]) << 24U) |
           (static_cast<std::uint32_t>(block[i * 4 + 1]) << 16U) |
           (static_cast<std::uint32_t>(block[i * 4 + 2]) << 8U) |
           static_cast<std::uint32_t>(block[i * 4 + 3]);
  }
  for (int i = 16; i < 64; ++i) {
    const std::uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3U);
    const std::uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10U);
    w[i] = w[i - 16] + s0 + w[i - 7] + s1;
  }

  std::uint32_t a = state[0];
  std::uint32_t b = state[1];
  std::uint32_t c = state[2];
  std::uint32_t d = state[3];
  std::uint32_t e = state[4];
  std::uint32_t f = state[5];
  std::uint32_t g = state[6];
  std::uint32_t h = state[7];

  for (int i = 0; i < 64; ++i) {
    const std::uint32_t s1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
    const std::uint32_t ch = (e & f) ^ ((~e) & g);
    const std::uint32_t temp1 = h + s1 + ch + kSha256K[static_cast<std::size_t>(i)] + w[i];
    const std::uint32_t s0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
    const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
    const std::uint32_t temp2 = s0 + maj;

    h = g;
    g = f;
    f = e;
    e = d + temp1;
    d = c;
    c = b;
    b = a;
    a = temp1 + temp2;
  }

  state[0] += a;
  state[1] += b;
  state[2] += c;
  state[3] += d;
  state[4] += e;
  state[5] += f;
  state[6] += g;
  state[7] += h;
}

// ---------------------------------------------------------------------------
// String and path helpers
// ---------------------------------------------------------------------------

std::string to_lower_ascii(std::string_view text) {
  std::string out;
  out.reserve(text.size());
  for (char c : text) {
    out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
  }
  return out;
}

bool is_milk_extension(std::string_view ext) {
  return to_lower_ascii(ext) == ".milk";
}

bool is_zip_extension(std::string_view ext) {
  return to_lower_ascii(ext) == ".zip";
}

// Validates a ZIP entry path as hostile input. Returns normalized forward-slash path or nullopt.
std::optional<std::string> validate_entry_path(std::string_view raw, std::size_t max_len) {
  if (raw.empty() || raw.size() > max_len) {
    return std::nullopt;
  }
  std::string normalized;
  normalized.reserve(raw.size());
  for (char c : raw) {
    const auto uc = static_cast<unsigned char>(c);
    if (uc < 0x20U || uc == 0x7FU) {
      return std::nullopt;
    }
    normalized.push_back(c == '\\' ? '/' : c);
  }
  if (normalized.front() == '/') {
    return std::nullopt;
  }
  if (normalized.size() >= 2 && normalized[1] == ':') {
    return std::nullopt; // Windows drive letter.
  }

  // Strip trailing slash for directory check, then inspect every component.
  std::string_view view = normalized;
  while (!view.empty() && view.back() == '/') {
    view.remove_suffix(1);
  }
  if (view.empty()) {
    return std::nullopt;
  }
  while (!view.empty()) {
    const std::size_t slash = view.find('/');
    const std::string_view comp = slash == std::string_view::npos ? view : view.substr(0, slash);
    if (comp.empty() || comp == "." || comp == "..") {
      return std::nullopt;
    }
    if (slash == std::string_view::npos) {
      break;
    }
    view.remove_prefix(slash + 1);
  }
  return normalized;
}

bool is_macos_metadata_path(std::string_view normalized) {
  if (normalized.starts_with("__MACOSX/")) {
    return true;
  }
  const std::size_t slash = normalized.rfind('/');
  const std::string_view base =
      slash == std::string_view::npos ? normalized : normalized.substr(slash + 1);
  return base == ".DS_Store" || base.starts_with("._");
}

bool is_safe_relative_manifest_path(const fs::path& rel) {
  if (rel.empty() || rel.is_absolute() || rel.has_root_path()) {
    return false;
  }
  for (const auto& comp : rel) {
    if (comp == ".." || comp == "." || comp.empty()) {
      return false;
    }
  }
  return true;
}

bool is_valid_milk_content(std::span<const std::uint8_t> bytes) {
  if (bytes.empty()) {
    return false;
  }
  // Reject binary garbage containing NUL bytes.
  if (std::memchr(bytes.data(), 0, bytes.size()) != nullptr) {
    return false;
  }
  // Require at least one non-whitespace printable character.
  return std::any_of(bytes.begin(), bytes.end(),
                     [](std::uint8_t b) { return b > 0x20U && b < 0x7FU; });
}

bool write_file_atomic(const fs::path& target, std::span<const std::uint8_t> bytes) {
  std::error_code ec;
  if (target.has_parent_path()) {
    fs::create_directories(target.parent_path(), ec);
    if (ec) {
      return false;
    }
  }
  fs::path tmp = target;
  tmp += ".tmp";
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out) {
      return false;
    }
    if (!bytes.empty()) {
      out.write(reinterpret_cast<const char*>(bytes.data()),
                static_cast<std::streamsize>(bytes.size()));
    }
    out.flush();
    out.close();
    if (!out) {
      fs::remove(tmp, ec);
      return false;
    }
  }
  fs::rename(tmp, target, ec);
  if (ec) {
    fs::remove(tmp, ec);
    return false;
  }
  return true;
}

std::optional<std::vector<std::uint8_t>>
read_file_bounded(const fs::path& path, std::size_t max_bytes, std::string& error) {
  std::error_code ec;
  const fs::file_status st = fs::symlink_status(path, ec);
  if (ec || !fs::exists(st)) {
    error = "file not found";
    return std::nullopt;
  }
  if (st.type() == fs::file_type::symlink) {
    error = "symlinks are not allowed";
    return std::nullopt;
  }
  if (st.type() != fs::file_type::regular) {
    error = "not a regular file";
    return std::nullopt;
  }
  const std::uintmax_t size = fs::file_size(path, ec);
  if (ec) {
    error = "cannot read file size";
    return std::nullopt;
  }
  if (size > max_bytes) {
    error = "file exceeds size limit";
    return std::nullopt;
  }
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    error = "cannot open file";
    return std::nullopt;
  }
  std::vector<std::uint8_t> buf(static_cast<std::size_t>(size));
  if (!buf.empty()) {
    in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
    if (!in || static_cast<std::size_t>(in.gcount()) != buf.size()) {
      error = "failed to read file";
      return std::nullopt;
    }
  }
  return buf;
}

bool is_set(const std::atomic<bool>* cancel) {
  return cancel != nullptr && cancel->load(std::memory_order_relaxed);
}

std::size_t max_bytes_of(const fs::path& name, const ImportLimits& limits) {
  return is_zip_extension(to_lower_ascii(name.extension().string())) ? limits.max_zip_bytes
                                                                     : limits.max_file_bytes;
}

#if !defined(_WIN32)
constexpr auto kCancelCheck = std::chrono::milliseconds(50);

// Runs `work(abandoned)` on a thread of its own and waits for it. A document provider can block a
// write for as long as it likes, and a read of a file that ignores O_NONBLOCK. So once `cancel` is
// set, this waits only `grace` longer, then returns nothing and leaves the thread to end by itself.
// `work` must own all it uses.
template <typename Work>
auto run_apart(Work work, const std::atomic<bool>* cancel, std::chrono::milliseconds grace)
    -> std::optional<std::invoke_result_t<Work&, const std::atomic<bool>&>> {
  struct State {
    std::promise<std::invoke_result_t<Work&, const std::atomic<bool>&>> promise;
    std::atomic<bool> abandoned{false};
  };
  const auto state = std::make_shared<State>();
  auto future = state->promise.get_future();
  std::thread([state, work = std::move(work)]() mutable {
    try {
      state->promise.set_value(work(state->abandoned));
    } catch (...) {
      state->promise.set_exception(std::current_exception());
    }
  }).detach();
  while (future.wait_for(kCancelCheck) != std::future_status::ready) {
    if (is_set(cancel)) {
      state->abandoned = true;
      if (future.wait_for(grace) != std::future_status::ready) {
        return std::nullopt;
      }
    }
  }
  return future.get();
}

struct FdContent {
  std::optional<std::vector<std::uint8_t>> bytes;
  std::string error;
};

std::optional<std::vector<std::uint8_t>> read_fd_bounded(int fd, std::size_t max_bytes,
                                                         const std::atomic<bool>& cancel,
                                                         std::string& error) {
  if (fd < 0) {
    error = "invalid file descriptor";
    return std::nullopt;
  }
  // poll() may call a file readable whose read() then blocks. Pipes and sockets heed this flag. A
  // file of a FUSE provider may not, and the kernel keeps it open until that read returns, even if
  // the descriptor is closed meanwhile.
  if (const int flags = ::fcntl(fd, F_GETFL); flags >= 0) {
    (void)::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
  }
  std::vector<std::uint8_t> bytes;
  std::array<std::uint8_t, 16384> chunk{};
  while (!cancel) {
    pollfd ready{.fd = fd, .events = POLLIN, .revents = 0};
    if (::poll(&ready, 1, static_cast<int>(kCancelCheck.count())) <= 0) {
      continue;
    }
    const ssize_t n = ::read(fd, chunk.data(), chunk.size());
    if (n < 0) {
      if (errno == EINTR) {
        continue;
      }
      if (errno == EAGAIN) { // Although poll() called it ready.
        std::this_thread::sleep_for(kCancelCheck);
        continue;
      }
      error = "read error";
      return std::nullopt;
    }
    if (n == 0) {
      return bytes;
    }
    if (bytes.size() + static_cast<std::size_t>(n) > max_bytes) {
      error = "exceeds size limit";
      return std::nullopt;
    }
    bytes.insert(bytes.end(), chunk.begin(), chunk.begin() + n);
  }
  error = "cancelled";
  return std::nullopt;
}

// Nothing when cancelled. The file is closed by then, unless its read() ignores O_NONBLOCK.
std::optional<FdContent> read_fd_apart(OwnedFd fd, std::size_t max_bytes,
                                       const std::atomic<bool>* cancel) {
  return run_apart(
      [fd = std::move(fd), max_bytes](const std::atomic<bool>& abandoned) mutable {
        const OwnedFd owned = std::move(fd);
        FdContent content;
        content.bytes = read_fd_bounded(owned.get(), max_bytes, abandoned, content.error);
        return content;
      },
      cancel, 4 * kCancelCheck);
}

std::string write_fd(int fd, std::span<const std::uint8_t> bytes) {
  while (!bytes.empty()) {
    const ssize_t n = ::write(fd, bytes.data(), bytes.size());
    if (n >= 0) {
      bytes = bytes.subspan(static_cast<std::size_t>(n));
    } else if (errno != EINTR) {
      return "failed to write export ZIP";
    }
  }
  return {};
}
#endif

// ---------------------------------------------------------------------------
// Imported manifest persistence
// ---------------------------------------------------------------------------

struct ImportedRecord {
  std::string id;
  std::string name;
  std::string author;
  std::string path; // Relative to imported_dir, forward slashes.
  std::string sha256;
  std::string thumbnail;
  bool favorite = false;
};

std::vector<ImportedRecord> read_imported_manifest(const fs::path& imported_dir) {
  const fs::path manifest_path = imported_dir / "manifest.json";
  std::string err;
  const auto bytes = read_file_bounded(manifest_path, std::size_t{8} * 1024U * 1024U, err);
  if (!bytes) {
    return {};
  }
  const std::string_view text(reinterpret_cast<const char*>(bytes->data()), bytes->size());
  const auto root = parse_json(text);
  if (!root || !root->is_object()) {
    return {};
  }
  const auto& root_obj = std::get<JsonObject>(root->data);
  if (const JsonValue* ver = find_field(root_obj, "version")) {
    if (!ver->is_number() || std::get<double>(ver->data) != 1.0) {
      return {};
    }
  }
  const JsonValue* presets_val = find_field(root_obj, "presets");
  if (presets_val == nullptr || !presets_val->is_array()) {
    return {};
  }

  std::vector<ImportedRecord> records;
  for (const JsonValue& item : std::get<JsonArray>(presets_val->data)) {
    if (!item.is_object()) {
      continue;
    }
    const auto& obj = std::get<JsonObject>(item.data);
    const JsonValue* id_val = find_field(obj, "id");
    const JsonValue* path_val = find_field(obj, "path");
    if (id_val == nullptr || !id_val->is_string() || path_val == nullptr ||
        !path_val->is_string()) {
      continue;
    }
    ImportedRecord rec;
    rec.id = std::get<std::string>(id_val->data);
    rec.path = std::get<std::string>(path_val->data);
    if (rec.id.empty() || rec.path.empty() || !is_safe_relative_manifest_path(fs::path(rec.path))) {
      continue;
    }
    if (const JsonValue* name_val = find_field(obj, "name");
        name_val != nullptr && name_val->is_string()) {
      rec.name = std::get<std::string>(name_val->data);
    }
    if (const JsonValue* author_val = find_field(obj, "author");
        author_val != nullptr && author_val->is_string()) {
      rec.author = std::get<std::string>(author_val->data);
    }
    if (const JsonValue* sha_val = find_field(obj, "sha256");
        sha_val != nullptr && sha_val->is_string()) {
      rec.sha256 = std::get<std::string>(sha_val->data);
    }
    if (const JsonValue* thumb_val = find_field(obj, "thumbnail");
        thumb_val != nullptr && thumb_val->is_string()) {
      const std::string& candidate = std::get<std::string>(thumb_val->data);
      if (!candidate.empty() && is_safe_relative_manifest_path(fs::path(candidate))) {
        rec.thumbnail = candidate;
      }
    }
    if (const JsonValue* fav_val = find_field(obj, "favorite");
        fav_val != nullptr && fav_val->is_bool()) {
      rec.favorite = std::get<bool>(fav_val->data);
    }
    if (rec.sha256.empty()) {
      std::string read_err;
      if (const auto file_bytes =
              read_file_bounded(imported_dir / fs::path(rec.path), 4U * 1024U * 1024U, read_err)) {
        rec.sha256 = sha256_hex(*file_bytes);
      }
    }
    records.push_back(std::move(rec));
  }
  return records;
}

bool write_imported_manifest(const fs::path& imported_dir,
                             const std::vector<ImportedRecord>& records) {
  std::string out = "{\n";
  out += "  \"version\": 1,\n";
  out += "  \"generated_by\": \"spectrae_import\",\n";
  out += "  \"presets\": [";
  if (!records.empty()) {
    out.push_back('\n');
    for (std::size_t i = 0; i < records.size(); ++i) {
      const ImportedRecord& r = records[i];
      out += "    {\n";
      out += std::format("      \"id\": \"{}\",\n", json_escape(r.id));
      out += std::format("      \"name\": \"{}\",\n", json_escape(r.name));
      out += std::format("      \"author\": \"{}\",\n", json_escape(r.author));
      out += std::format("      \"path\": \"{}\",\n", json_escape(r.path));
      out += "      \"tier\": \"tv-safe\",\n";
      out += std::format("      \"sha256\": \"{}\",\n", json_escape(r.sha256));
      out += std::format("      \"thumbnail\": \"{}\",\n", json_escape(r.thumbnail));
      out += std::format("      \"favorite\": {}\n", r.favorite ? "true" : "false");
      out += (i + 1U < records.size()) ? "    },\n" : "    }\n";
    }
    out += "  ";
  }
  out += "]\n}\n";
  const auto span =
      std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(out.data()), out.size());
  return write_file_atomic(imported_dir / "manifest.json", span);
}

// ---------------------------------------------------------------------------
// Import session state
// ---------------------------------------------------------------------------

struct ZipManifestMeta {
  std::string name;
  std::string author;
  bool favorite = false;
};

std::map<std::string, ZipManifestMeta, std::less<>>
parse_exported_zip_manifest(std::span<const std::uint8_t> bytes) {
  std::map<std::string, ZipManifestMeta, std::less<>> map;
  const std::string_view text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
  const auto root = parse_json(text);
  if (!root || !root->is_object()) {
    return map;
  }
  const auto& root_obj = std::get<JsonObject>(root->data);
  bool from_spectrae_export = false;
  if (const JsonValue* gen = find_field(root_obj, "generated_by");
      gen != nullptr && gen->is_string()) {
    from_spectrae_export = (std::get<std::string>(gen->data) == "spectrae_export");
  }
  const JsonValue* presets_val = find_field(root_obj, "presets");
  if (presets_val == nullptr || !presets_val->is_array()) {
    return map;
  }
  for (const JsonValue& item : std::get<JsonArray>(presets_val->data)) {
    if (!item.is_object()) {
      continue;
    }
    const auto& obj = std::get<JsonObject>(item.data);
    const JsonValue* path_val = find_field(obj, "path");
    if (path_val == nullptr || !path_val->is_string()) {
      continue;
    }
    std::string path = std::get<std::string>(path_val->data);
    std::replace(path.begin(), path.end(), '\\', '/');
    ZipManifestMeta meta;
    meta.favorite = from_spectrae_export;
    if (const JsonValue* name_val = find_field(obj, "name");
        name_val != nullptr && name_val->is_string()) {
      meta.name = std::get<std::string>(name_val->data);
    }
    if (const JsonValue* author_val = find_field(obj, "author");
        author_val != nullptr && author_val->is_string()) {
      meta.author = std::get<std::string>(author_val->data);
    }
    if (const JsonValue* fav_val = find_field(obj, "favorite");
        fav_val != nullptr && fav_val->is_bool()) {
      meta.favorite = std::get<bool>(fav_val->data);
    }
    if (!path.empty()) {
      map[std::move(path)] = std::move(meta);
    }
  }
  return map;
}

class ImportSession {
public:
  ImportSession(const fs::path& imported_dir, const ImportLimits& limits,
                std::span<const core::PresetMetadata> existing_presets,
                const std::atomic<bool>* cancel)
      : imported_dir_(imported_dir), limits_(limits), cancel_(cancel),
        records_(read_imported_manifest(imported_dir)), stored_records_(records_.size()) {
    for (const ImportedRecord& r : records_) {
      if (!r.sha256.empty()) {
        seen_hashes_.emplace(r.sha256, r.id);
      }
      seen_ids_.insert(r.id);
    }
    for (const core::PresetMetadata& preset : existing_presets) {
      if (is_set(cancel_)) {
        return; // Nothing is imported any more, so no duplicate gets through.
      }
      if (preset.imported || preset.path.empty()) {
        continue;
      }
      std::string err;
      if (const auto bytes =
              read_file_bounded(fs::path(preset.path), limits_.max_file_bytes, err)) {
        seen_hashes_.try_emplace(sha256_hex(*bytes), preset.id);
      }
    }
  }

  // Nothing that is not in the manifest stays behind, whatever ends the import.
  ~ImportSession() {
    roll_back();
  }
  ImportSession(const ImportSession&) = delete;
  ImportSession& operator=(const ImportSession&) = delete;

  void add_milk(std::string_view display_name, std::span<const std::uint8_t> bytes,
                const ZipManifestMeta* manifest_meta, ImportResult& result) {
    if (bytes.size() > limits_.max_file_bytes) {
      ++result.failed;
      result.errors.push_back(std::string(display_name) + ": exceeds file size limit");
      return;
    }
    if (!is_valid_milk_content(bytes)) {
      ++result.failed;
      result.errors.push_back(std::string(display_name) + ": invalid preset content");
      return;
    }
    const std::string hash = sha256_hex(bytes);
    if (const auto it = seen_hashes_.find(hash); it != seen_hashes_.end()) {
      ++result.duplicates;
      if (manifest_meta != nullptr && manifest_meta->favorite) {
        result.favorite_ids.push_back(it->second);
      }
      return;
    }

    const fs::path p(display_name);
    const std::string raw_stem = p.stem().string();
    const std::string ascii_stem = sanitize_ascii_stem(raw_stem, 55U);
    const std::string hash8 = hash.substr(0, 8);
    std::string unique_stem = ascii_stem + "_" + hash8;
    std::string id = "imported/" + unique_stem;
    for (int suffix = 2; seen_ids_.contains(id); ++suffix) {
      unique_stem = ascii_stem + "_" + hash8 + "_" + std::to_string(suffix);
      id = "imported/" + unique_stem;
    }
    const std::string rel_path = "presets/" + unique_stem + ".milk";

    if (!write_new(imported_dir_ / fs::path(rel_path), bytes)) {
      ++result.failed;
      result.errors.push_back(std::string(display_name) + ": failed to write preset file");
      return;
    }

    std::string title;
    std::string author;
    if (manifest_meta != nullptr && !manifest_meta->name.empty()) {
      title = manifest_meta->name;
      author = manifest_meta->author;
    } else {
      core::PresetName parsed = core::split_preset_name(raw_stem);
      title = parsed.title.empty() ? ascii_stem : std::move(parsed.title);
      author = std::move(parsed.author);
    }

    const bool favorite = manifest_meta != nullptr && manifest_meta->favorite;
    records_.push_back(ImportedRecord{
        .id = id,
        .name = std::move(title),
        .author = std::move(author),
        .path = rel_path,
        .sha256 = hash,
        .thumbnail = {},
        .favorite = favorite,
    });
    seen_hashes_.emplace(hash, id);
    seen_ids_.insert(id);
    if (favorite) {
      result.favorite_ids.push_back(id);
    }
    dirty_ = true;
    ++result.added;
  }

  void add_texture(std::string_view filename, std::span<const std::uint8_t> bytes,
                   ImportResult& result) {
    if (bytes.empty() || bytes.size() > limits_.max_file_bytes) {
      ++result.failed;
      result.errors.push_back(std::string(filename) + ": invalid texture size");
      return;
    }
    const fs::path p(filename);
    const std::string ext = to_lower_ascii(p.extension().string());
    if (!is_projectm_texture_extension(ext)) {
      ++result.failed;
      result.errors.push_back(std::string(filename) + ": unsupported texture extension");
      return;
    }
    const std::string stem = sanitize_ascii_stem(p.stem().string(), 64U);
    const fs::path dest = imported_dir_ / "textures" / (stem + ext);
    if (!write_new(dest, bytes)) {
      ++result.failed;
      result.errors.push_back(std::string(filename) + ": failed to write texture");
      return;
    }
    ++result.textures_added;
  }

  void import_zip_bytes(std::string_view zip_name, std::span<const std::uint8_t> zip_bytes,
                        ImportResult& result) {
    if (zip_bytes.empty() || zip_bytes.size() > limits_.max_zip_bytes) {
      ++result.failed;
      result.errors.push_back(std::string(zip_name) + ": invalid ZIP size");
      return;
    }

    struct ZipGuard {
      mz_zip_archive zip{};
      bool open = false;
      ~ZipGuard() {
        if (open) {
          mz_zip_reader_end(&zip);
        }
      }
    } guard;

    if (!mz_zip_reader_init_mem(&guard.zip, zip_bytes.data(), zip_bytes.size(), 0)) {
      ++result.failed;
      result.errors.push_back(std::string(zip_name) + ": corrupt or unreadable ZIP");
      return;
    }
    guard.open = true;

    const mz_uint num_files = mz_zip_reader_get_num_files(&guard.zip);
    if (num_files == 0U) {
      ++result.failed;
      result.errors.push_back(std::string(zip_name) + ": empty ZIP archive");
      return;
    }
    if (num_files > limits_.max_entries) {
      ++result.failed;
      result.errors.push_back(std::string(zip_name) + ": too many entries in ZIP");
      return;
    }

    struct ExtractedEntry {
      enum class Kind : std::uint8_t { Milk, Texture, Manifest };
      Kind kind = Kind::Milk;
      std::string normalized_path;
      std::vector<std::uint8_t> data;
    };

    std::vector<ExtractedEntry> extracted;
    for (mz_uint i = 0; i < num_files; ++i) {
      if (is_set(cancel_)) {
        return;
      }
      mz_zip_archive_file_stat stat{};
      if (!mz_zip_reader_file_stat(&guard.zip, i, &stat)) {
        ++result.failed;
        result.errors.push_back(std::string(zip_name) + ": unreadable ZIP entry");
        continue;
      }

      const std::string_view raw_name(stat.m_filename);
      const bool is_dir = mz_zip_reader_is_file_a_directory(&guard.zip, i) != 0;
      const auto norm = validate_entry_path(raw_name, limits_.max_filename_len);
      if (!norm) {
        ++result.failed;
        result.errors.push_back(std::string(raw_name) + ": unsafe path");
        continue;
      }
      if (is_macos_metadata_path(*norm)) {
        continue;
      }

      // Check Unix file mode bits in external_attr for symlinks and special files.
      const std::uint32_t unix_mode = (stat.m_external_attr >> 16U) & 0xFFFFU;
      const std::uint32_t file_type = unix_mode & 0xF000U;
      if (file_type == 0xA000U) {
        ++result.failed;
        result.errors.push_back(*norm + ": symlinks are not allowed");
        continue;
      }
      if (file_type == 0x1000U || file_type == 0x2000U || file_type == 0x6000U ||
          file_type == 0xC000U) {
        ++result.failed;
        result.errors.push_back(*norm + ": special files are not allowed");
        continue;
      }
      if (is_dir) {
        continue;
      }

      const fs::path entry_path(*norm);
      const std::string ext = to_lower_ascii(entry_path.extension().string());
      ExtractedEntry::Kind kind = ExtractedEntry::Kind::Milk;
      if (is_milk_extension(ext)) {
        kind = ExtractedEntry::Kind::Milk;
      } else if (is_projectm_texture_extension(ext)) {
        kind = ExtractedEntry::Kind::Texture;
      } else if (to_lower_ascii(*norm) == "manifest.json") {
        kind = ExtractedEntry::Kind::Manifest;
      } else {
        ++result.failed;
        result.errors.push_back(*norm + ": unsupported file type");
        continue;
      }

      // Pre-check declared uncompressed size before allocating or decompressing.
      if (stat.m_uncomp_size > limits_.max_file_bytes ||
          stat.m_uncomp_size > limits_.max_total_bytes - total_bytes_) {
        ++result.failed;
        result.errors.push_back(*norm + ": exceeds uncompressed size limit");
        continue;
      }

      // Stream-extract with a hard byte limit to stop zip bombs with forged headers.
      mz_zip_reader_extract_iter_state* iter = mz_zip_reader_extract_iter_new(&guard.zip, i, 0);
      if (iter == nullptr) {
        ++result.failed;
        result.errors.push_back(*norm + ": failed to initialize extraction");
        continue;
      }

      std::vector<std::uint8_t> buf;
      buf.reserve(static_cast<std::size_t>(std::min<mz_uint64>(stat.m_uncomp_size, 65536U)));
      std::array<std::uint8_t, 16384> chunk{};
      bool limit_exceeded = false;
      for (;;) {
        const std::size_t n = mz_zip_reader_extract_iter_read(iter, chunk.data(), chunk.size());
        if (n == 0U) {
          break;
        }
        if (buf.size() + n > limits_.max_file_bytes ||
            total_bytes_ + buf.size() + n > limits_.max_total_bytes) {
          limit_exceeded = true;
          break;
        }
        buf.insert(buf.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(n));
      }
      const mz_bool iter_ok = mz_zip_reader_extract_iter_free(iter);
      if (limit_exceeded) {
        ++result.failed;
        result.errors.push_back(*norm + ": exceeded uncompressed size limit (zip bomb)");
        continue;
      }
      if (!iter_ok) {
        ++result.failed;
        result.errors.push_back(*norm + ": corrupted compressed data");
        continue;
      }

      total_bytes_ += buf.size();
      extracted.push_back(ExtractedEntry{kind, *norm, std::move(buf)});
    }

    std::map<std::string, ZipManifestMeta, std::less<>> zip_manifest;
    for (const ExtractedEntry& e : extracted) {
      if (e.kind == ExtractedEntry::Kind::Manifest) {
        zip_manifest = parse_exported_zip_manifest(e.data);
        break;
      }
    }

    // Not cancelled from here on: a visual must not end up in the manifest without its textures.
    for (const ExtractedEntry& e : extracted) {
      if (e.kind == ExtractedEntry::Kind::Milk) {
        const auto it = zip_manifest.find(e.normalized_path);
        const ZipManifestMeta* meta = it != zip_manifest.end() ? &it->second : nullptr;
        add_milk(fs::path(e.normalized_path).filename().string(), e.data, meta, result);
      } else if (e.kind == ExtractedEntry::Kind::Texture) {
        add_texture(fs::path(e.normalized_path).filename().string(), e.data, result);
      }
    }
  }

  void import_bytes(std::string_view display_name, std::span<const std::uint8_t> bytes,
                    ImportResult& result) {
    const std::string ext = to_lower_ascii(fs::path(display_name).extension().string());
    if (is_zip_extension(ext)) {
      import_zip_bytes(display_name, bytes, result);
      return;
    }
    if (is_milk_extension(ext)) {
      if (bytes.size() > limits_.max_total_bytes - total_bytes_) {
        ++result.failed;
        result.errors.push_back(std::string(display_name) + ": exceeds total size limit");
        return;
      }
      total_bytes_ += bytes.size();
      add_milk(display_name, bytes, nullptr, result);
      return;
    }
    ++result.failed;
    result.errors.push_back(std::string(display_name) + ": unsupported file type");
  }

  // The files after this count towards a total size limit of their own.
  void start_new_total() {
    total_bytes_ = 0;
  }

  // Publishes the import: the files first, so nobody reads a manifest whose files are not there. If
  // that fails, nothing of it stays, and `result` says so.
  void commit(ImportResult& result) {
    if (put_replacements() && (!dirty_ || write_imported_manifest(imported_dir_, records_))) {
      uncommitted_.clear();
      for (const auto& [path, backup] : std::exchange(backups_, {})) {
        std::error_code ec;
        fs::remove(backup, ec);
      }
      return;
    }
    roll_back();
    result.errors.push_back("failed to publish the import");
    result.failed += std::max<std::size_t>(std::exchange(result.added, 0U), 1U);
    result.textures_added = 0;
    std::erase_if(result.favorite_ids, [this](const std::string& id) {
      return std::any_of(records_.begin() + static_cast<std::ptrdiff_t>(stored_records_),
                         records_.end(), [&id](const ImportedRecord& r) { return r.id == id; });
    });
  }

private:
  // A file that is there already keeps its content until commit().
  bool write_new(const fs::path& path, std::span<const std::uint8_t> bytes) {
    fs::path target = path;
    std::error_code ec;
    if (fs::exists(path, ec)) {
      target += ".new";
    }
    if (!write_file_atomic(target, bytes)) {
      return false;
    }
    uncommitted_.push_back(target);
    if (target != path) {
      replacements_[path] = target;
    }
    return true;
  }

  // Puts the staged files in place of the old ones, and keeps a copy of those.
  bool put_replacements() {
    for (const auto& [path, staged] : replacements_) {
      fs::path backup = path;
      backup += ".bak";
      std::error_code ec;
      fs::copy_file(path, backup, fs::copy_options::overwrite_existing, ec);
      if (ec) {
        uncommitted_.push_back(backup); // Not whole.
        return false;
      }
      backups_.emplace_back(path, backup);
      fs::rename(staged, path, ec);
      if (ec) {
        return false;
      }
    }
    return true;
  }

  void roll_back() {
    std::error_code ec;
    for (const auto& [path, backup] : backups_) {
      fs::rename(backup, path, ec);
    }
    backups_.clear();
    for (const fs::path& path : uncommitted_) {
      fs::remove(path, ec);
    }
    uncommitted_.clear();
  }

  fs::path imported_dir_;
  ImportLimits limits_;
  const std::atomic<bool>* cancel_;
  std::vector<ImportedRecord> records_;
  std::size_t stored_records_;                // How many of them were there before this import.
  std::vector<fs::path> uncommitted_;         // New files that the manifest does not cover yet.
  std::map<fs::path, fs::path> replacements_; // Each existing file, and the new one to put there.
  std::vector<std::pair<fs::path, fs::path>> backups_; // Each replaced file, and its old content.
  std::map<std::string, std::string, std::less<>> seen_hashes_;
  std::set<std::string, std::less<>> seen_ids_;
  std::size_t total_bytes_ = 0;
  bool dirty_ = false;
};

// ---------------------------------------------------------------------------
// Texture sampler reference scanner (matches tools/pack/build_pack.py)
// ---------------------------------------------------------------------------

bool is_ident_char(char c) {
  const auto uc = static_cast<unsigned char>(c);
  return std::isalnum(uc) != 0 || c == '_';
}

bool is_builtin_sampler(std::string_view token) {
  static constexpr std::array<std::string_view, 14> kBuiltins = {
      "main",     "blur1",       "blur2",       "blur3",  "noise_lq", "noise_lq_lite", "noise_mq",
      "noise_hq", "noisevol_lq", "noisevol_hq", "rand00", "rand01",   "rand02",        "rand03",
  };
  return std::find(kBuiltins.begin(), kBuiltins.end(), token) != kBuiltins.end();
}

} // namespace

std::string sha256_hex(std::span<const std::uint8_t> data) {
  std::array<std::uint32_t, 8> state = {
      0x6a09e667U, 0xbb67ae85U, 0x3c6ef372U, 0xa54ff53aU,
      0x510e527fU, 0x9b05688cU, 0x1f83d9abU, 0x5be0cd19U,
  };

  std::size_t offset = 0;
  while (offset + 64U <= data.size()) {
    sha256_transform(state, data.data() + offset);
    offset += 64U;
  }

  std::uint8_t tail[128] = {};
  const std::size_t rem = data.size() - offset;
  if (rem > 0U) {
    std::memcpy(tail, data.data() + offset, rem);
  }
  tail[rem] = 0x80U;
  const std::size_t padded_len = (rem < 56U) ? 64U : 128U;
  const std::uint64_t bit_len = static_cast<std::uint64_t>(data.size()) * 8U;
  for (int i = 0; i < 8; ++i) {
    tail[padded_len - 1U - static_cast<std::size_t>(i)] =
        static_cast<std::uint8_t>((bit_len >> (static_cast<unsigned>(i) * 8U)) & 0xFFU);
  }
  sha256_transform(state, tail);
  if (padded_len == 128U) {
    sha256_transform(state, tail + 64);
  }

  static constexpr char kHex[] = "0123456789abcdef";
  std::string out;
  out.reserve(64);
  for (std::uint32_t word : state) {
    for (int shift = 28; shift >= 0; shift -= 4) {
      out.push_back(kHex[(word >> static_cast<unsigned>(shift)) & 0xFU]);
    }
  }
  return out;
}

bool is_projectm_texture_extension(std::string_view extension) {
  const std::string lower = to_lower_ascii(extension);
  return lower == ".jpg" || lower == ".jpeg" || lower == ".dds" || lower == ".png" ||
         lower == ".tga" || lower == ".bmp" || lower == ".dib";
}

std::string sanitize_ascii_stem(std::string_view raw, std::size_t max_len) {
  std::string cleaned;
  cleaned.reserve(std::min(raw.size(), max_len));
  bool prev_underscore = false;
  for (char c : raw) {
    const auto uc = static_cast<unsigned char>(c);
    const bool ok = std::isalnum(uc) != 0 || c == '.' || c == '_' || c == '-';
    if (ok) {
      cleaned.push_back(c);
      prev_underscore = false;
    } else if (!prev_underscore) {
      cleaned.push_back('_');
      prev_underscore = true;
    }
  }
  const auto is_trim = [](char c) { return c == '.' || c == '_' || c == '-'; };
  while (!cleaned.empty() && is_trim(cleaned.front())) {
    cleaned.erase(cleaned.begin());
  }
  if (cleaned.size() > max_len) {
    cleaned.resize(max_len);
  }
  while (!cleaned.empty() && is_trim(cleaned.back())) {
    cleaned.pop_back();
  }
  return cleaned.empty() ? "preset" : cleaned;
}

std::vector<std::string> extract_texture_references(std::string_view milk_text) {
  std::set<std::string> refs;
  const std::string lower = to_lower_ascii(milk_text);
  constexpr std::string_view kPrefix = "sampler_";
  std::size_t pos = 0;
  while ((pos = lower.find(kPrefix, pos)) != std::string::npos) {
    if (pos > 0 && is_ident_char(lower[pos - 1])) {
      pos += kPrefix.size();
      continue;
    }
    std::size_t token_start = pos + kPrefix.size();
    std::size_t token_end = token_start;
    while (token_end < lower.size() && is_ident_char(lower[token_end])) {
      ++token_end;
    }
    std::string_view token = std::string_view(lower).substr(token_start, token_end - token_start);
    pos = token_end;
    if (token.empty()) {
      continue;
    }
    // Strip optional MilkDrop filter/wrap qualifier prefix (fw_, fc_, pw_, pc_).
    if (token.size() > 3 && token[2] == '_') {
      const std::string_view qual = token.substr(0, 3);
      if (qual == "fw_" || qual == "fc_" || qual == "pw_" || qual == "pc_") {
        token.remove_prefix(3);
      }
    }
    if (!token.empty() && !is_builtin_sampler(token)) {
      refs.emplace(token);
    }
  }
  return std::vector<std::string>(refs.begin(), refs.end());
}

ImportResult import_preset_paths(const fs::path& imported_dir, std::span<const fs::path> paths,
                                 const ImportLimits& limits,
                                 std::span<const core::PresetMetadata> existing_presets,
                                 const std::atomic<bool>* cancel) {
  ImportResult result;
  if (paths.empty()) {
    return result;
  }
  if (paths.size() > limits.max_entries) {
    result.failed = paths.size();
    result.errors.push_back("too many files selected");
    return result;
  }

  ImportSession session(imported_dir, limits, existing_presets, cancel);
  for (const fs::path& path : paths) {
    if (is_set(cancel)) {
      break;
    }
    const std::string display = path.filename().string();
    std::string err;
    const auto bytes = read_file_bounded(path, max_bytes_of(path, limits), err);
    if (!bytes) {
      ++result.failed;
      result.errors.push_back(display + ": " + err);
      continue;
    }
    session.import_bytes(display, *bytes, result);
  }
  session.commit(result);
  return result;
}

ImportResult import_preset_bytes(const fs::path& imported_dir, std::string_view display_name,
                                 std::span<const std::uint8_t> bytes, const ImportLimits& limits,
                                 std::span<const core::PresetMetadata> existing_presets) {
  ImportResult result;
  ImportSession session(imported_dir, limits, existing_presets, nullptr);
  session.import_bytes(display_name, bytes, result);
  session.commit(result);
  return result;
}

#if !defined(_WIN32)
OwnedFd::~OwnedFd() {
  if (fd_ >= 0) {
    ::close(fd_);
  }
}

ImportResult import_preset_fds(const fs::path& imported_dir, std::vector<ImportFile> files,
                               const ImportLimits& limits,
                               std::span<const core::PresetMetadata> existing_presets,
                               const std::atomic<bool>* cancel) {
  ImportResult result;
  ImportSession session(imported_dir, limits, existing_presets, cancel);
  for (ImportFile& file : files) {
    const auto content = read_fd_apart(std::move(file.fd), max_bytes_of(file.name, limits), cancel);
    if (is_set(cancel) || !content) {
      break;
    }
    if (!content->bytes) {
      ++result.failed;
      result.errors.push_back(file.name + ": " + content->error);
      continue;
    }
    session.start_new_total();
    session.import_bytes(file.name, *content->bytes, result);
  }
  session.commit(result);
  return result;
}
#endif

ExportResult export_liked_to_bytes(std::span<const core::PresetMetadata> presets,
                                   std::span<const fs::path> texture_search_dirs,
                                   std::vector<std::uint8_t>& out_zip, const ImportLimits& limits) {
  ExportResult result;
  out_zip.clear();

  std::vector<const core::PresetMetadata*> liked;
  for (const core::PresetMetadata& preset : presets) {
    if (preset.favorite && !preset.banned && !preset.built_in &&
        preset.tier != core::PresetTier::Blocked) {
      liked.push_back(&preset);
    }
  }
  if (liked.empty()) {
    result.failure = ExportFailure::NothingLiked;
    result.error = "No liked visuals to export";
    return result;
  }

  struct ZipWriterGuard {
    mz_zip_archive zip{};
    bool active = false;
    ~ZipWriterGuard() {
      if (active) {
        mz_zip_writer_end(&zip);
      }
    }
  } guard;

  if (!mz_zip_writer_init_heap(&guard.zip, 0, 65536)) {
    result.error = "failed to initialize ZIP writer";
    return result;
  }
  guard.active = true;

  struct ManifestEntry {
    std::string id;
    std::string name;
    std::string author;
    std::string path;
  };
  std::vector<ManifestEntry> manifest_entries;
  std::set<std::string> used_preset_paths;
  std::set<std::string> referenced_textures;
  std::size_t entries_added = 0;
  std::size_t total_uncompressed = 0;
  // Reserve 1 entry for manifest.json so total ZIP entries never exceed limits.max_entries.
  const std::size_t max_content_entries = limits.max_entries > 1U ? limits.max_entries - 1U : 0U;

  for (const core::PresetMetadata* preset : liked) {
    if (entries_added >= max_content_entries) {
      ++result.presets_skipped;
      continue;
    }
    std::string read_err;
    const auto bytes = read_file_bounded(fs::path(preset->path), limits.max_file_bytes, read_err);
    if (!bytes) {
      ++result.presets_skipped;
      continue;
    }
    if (bytes->size() > limits.max_total_bytes - total_uncompressed) {
      ++result.presets_skipped;
      continue;
    }

    const std::string base_stem = sanitize_ascii_stem(
        preset->name.empty() ? fs::path(preset->path).stem().string() : preset->name, 60U);
    std::string zip_rel = "presets/" + base_stem + ".milk";
    for (int n = 2; used_preset_paths.contains(zip_rel); ++n) {
      zip_rel = "presets/" + base_stem + "_" + std::to_string(n) + ".milk";
    }
    if (zip_rel.size() > limits.max_filename_len) {
      ++result.presets_skipped;
      continue;
    }
    used_preset_paths.insert(zip_rel);

    if (!mz_zip_writer_add_mem(&guard.zip, zip_rel.c_str(), bytes->data(), bytes->size(),
                               MZ_DEFAULT_LEVEL)) {
      result.error = "failed to write preset to ZIP";
      return result;
    }
    ++entries_added;
    total_uncompressed += bytes->size();

    const std::string_view milk_text(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    for (const std::string& ref : extract_texture_references(milk_text)) {
      referenced_textures.insert(ref);
    }

    manifest_entries.push_back(ManifestEntry{
        .id = preset->id,
        .name = preset->name,
        .author = preset->author,
        .path = zip_rel,
    });
    ++result.presets_exported;
  }

  if (manifest_entries.empty()) {
    result.failure = ExportFailure::Unreadable;
    result.error = "could not read liked preset files";
    return result;
  }

  // Build manifest.json first so its uncompressed size is accounted for against limits.
  std::string manifest = "{\n";
  manifest += "  \"version\": 1,\n";
  manifest += "  \"generated_by\": \"spectrae_export\",\n";
  manifest += "  \"presets\": [\n";
  for (std::size_t i = 0; i < manifest_entries.size(); ++i) {
    const ManifestEntry& e = manifest_entries[i];
    manifest += "    {\n";
    manifest += std::format("      \"id\": \"{}\",\n", json_escape(e.id));
    manifest += std::format("      \"name\": \"{}\",\n", json_escape(e.name));
    manifest += std::format("      \"author\": \"{}\",\n", json_escape(e.author));
    manifest += std::format("      \"path\": \"{}\",\n", json_escape(e.path));
    manifest += "      \"tier\": \"tv-safe\",\n";
    manifest += "      \"favorite\": true\n";
    manifest += (i + 1U < manifest_entries.size()) ? "    },\n" : "    }\n";
  }
  manifest += "  ]\n}\n";

  if (manifest.size() > limits.max_file_bytes ||
      manifest.size() > limits.max_total_bytes - total_uncompressed) {
    result.failure = ExportFailure::TooLarge;
    result.error = "export exceeds archive size limit";
    return result;
  }
  total_uncompressed += manifest.size();

  // Locate and bundle referenced textures from the search directories within ImportLimits.
  if (!referenced_textures.empty() && entries_added < max_content_entries) {
    std::map<std::string, fs::path, std::less<>> available_textures;
    for (const fs::path& dir : texture_search_dirs) {
      std::error_code ec;
      if (dir.empty() || !fs::is_directory(dir, ec)) {
        continue;
      }
      for (const fs::directory_entry& entry : fs::directory_iterator(dir, ec)) {
        if (ec) {
          break;
        }
        if (!entry.is_regular_file(ec)) {
          continue;
        }
        const fs::path p = entry.path();
        if (!is_projectm_texture_extension(p.extension().string())) {
          continue;
        }
        const std::string stem_lower = to_lower_ascii(p.stem().string());
        available_textures.try_emplace(stem_lower, p);
      }
    }

    std::set<std::string> added_tex_paths;
    for (const std::string& ref : referenced_textures) {
      if (entries_added >= max_content_entries) {
        break;
      }
      const auto it = available_textures.find(ref);
      if (it == available_textures.end()) {
        continue;
      }
      std::string read_err;
      const auto tex_bytes = read_file_bounded(it->second, limits.max_file_bytes, read_err);
      if (!tex_bytes || tex_bytes->size() > limits.max_total_bytes - total_uncompressed) {
        continue;
      }
      const std::string ext = to_lower_ascii(it->second.extension().string());
      const std::string tex_name = sanitize_ascii_stem(it->second.stem().string(), 64U) + ext;
      const std::string zip_rel = "textures/" + tex_name;
      if (zip_rel.size() > limits.max_filename_len || !added_tex_paths.insert(zip_rel).second) {
        continue;
      }
      if (!mz_zip_writer_add_mem(&guard.zip, zip_rel.c_str(), tex_bytes->data(), tex_bytes->size(),
                                 MZ_DEFAULT_LEVEL)) {
        result.error = "failed to write texture to ZIP";
        return result;
      }
      ++entries_added;
      total_uncompressed += tex_bytes->size();
      ++result.textures_exported;
    }
  }

  if (!mz_zip_writer_add_mem(&guard.zip, "manifest.json", manifest.data(), manifest.size(),
                             MZ_DEFAULT_LEVEL)) {
    result.error = "failed to write manifest to ZIP";
    return result;
  }

  void* heap_buf = nullptr;
  std::size_t heap_size = 0;
  if (!mz_zip_writer_finalize_heap_archive(&guard.zip, &heap_buf, &heap_size)) {
    result.error = "failed to finalize ZIP archive";
    return result;
  }
  if (heap_size > limits.max_zip_bytes) {
    mz_free(heap_buf);
    result.failure = ExportFailure::TooLarge;
    result.error = "export exceeds archive size limit";
    return result;
  }
  out_zip.assign(static_cast<const std::uint8_t*>(heap_buf),
                 static_cast<const std::uint8_t*>(heap_buf) + heap_size);
  mz_free(heap_buf);
  result.ok = true;
  return result;
}

ExportResult export_liked_to_file(std::span<const core::PresetMetadata> presets,
                                  std::span<const fs::path> texture_search_dirs,
                                  const fs::path& output_zip_path, const ImportLimits& limits) {
  std::vector<std::uint8_t> zip_bytes;
  ExportResult result = export_liked_to_bytes(presets, texture_search_dirs, zip_bytes, limits);
  if (!result.ok) {
    return result;
  }
  if (!write_file_atomic(output_zip_path, zip_bytes)) {
    result.ok = false;
    result.error = "failed to write export ZIP file";
  }
  return result;
}

#if !defined(_WIN32)
ExportResult export_liked_to_fd(std::span<const core::PresetMetadata> presets,
                                std::span<const fs::path> texture_search_dirs, OwnedFd fd,
                                const ImportLimits& limits, const std::atomic<bool>* closing) {
  constexpr auto kLongestQuitDelay = std::chrono::seconds(2);
  ExportResult result;
  if (fd.get() < 0) {
    result.error = "invalid file descriptor";
    return result;
  }
  std::vector<std::uint8_t> zip_bytes;
  result = export_liked_to_bytes(presets, texture_search_dirs, zip_bytes, limits);
  if (!result.ok) {
    return result;
  }
  const auto error = run_apart(
      [fd = std::move(fd), bytes = std::move(zip_bytes)](const std::atomic<bool>&) mutable {
        const OwnedFd owned = std::move(fd);
        return write_fd(owned.get(), bytes);
      },
      closing, kLongestQuitDelay);
  result.error = error.value_or("the file is still being written");
  result.ok = result.error.empty();
  return result;
}
#endif

bool save_imported_thumbnail(const fs::path& imported_dir, std::string_view preset_id,
                             std::string_view thumbnail_rel_path) {
  if (preset_id.empty() || thumbnail_rel_path.empty() ||
      !is_safe_relative_manifest_path(fs::path(thumbnail_rel_path))) {
    return false;
  }
  std::vector<ImportedRecord> records = read_imported_manifest(imported_dir);
  bool found = false;
  for (ImportedRecord& rec : records) {
    if (rec.id == preset_id) {
      rec.thumbnail = std::string(thumbnail_rel_path);
      found = true;
      break;
    }
  }
  return found && write_imported_manifest(imported_dir, records);
}

std::vector<core::PresetMetadata> load_imported_presets(const fs::path& imported_dir) {
  if (imported_dir.empty()) {
    return {}; // Not the manifest of the working directory.
  }
  const std::vector<ImportedRecord> records = read_imported_manifest(imported_dir);
  std::vector<core::PresetMetadata> out;
  out.reserve(records.size());
  for (const ImportedRecord& rec : records) {
    core::PresetMetadata meta;
    meta.id = rec.id;
    meta.name = rec.name.empty() ? rec.id : rec.name;
    meta.author = rec.author;
    meta.path = (imported_dir / fs::path(rec.path)).string();
    meta.tier = core::PresetTier::TvSafe;
    // Imports have no avg_motion (so mood_of() returns Flow) and no flashes_per_second.
    meta.favorite = rec.favorite;
    meta.thumbnail = rec.thumbnail;
    meta.imported = true;
    out.push_back(std::move(meta));
  }
  return out;
}

} // namespace spectrae::adapters::preset_manifest
