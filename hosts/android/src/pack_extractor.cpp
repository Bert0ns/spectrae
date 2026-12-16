#include "hosts/android/pack_extractor.hpp"

#include <fstream>
#include <iterator>
#include <set>
#include <system_error>
#include <vector>

namespace spectrae::hosts::android {
namespace {

namespace fs = std::filesystem;

constexpr std::string_view kPackDirName = "preset_pack";
constexpr std::string_view kStampFileName = ".pack_version";
constexpr std::string_view kVersionAsset = "pack_version.txt";
constexpr std::string_view kFileListAsset = "pack_files.txt";
constexpr std::string_view kManifestFile = "manifest.json";

std::string trim(std::string_view text) {
  constexpr std::string_view kWhitespace = " \t\r\n";
  const std::size_t start = text.find_first_not_of(kWhitespace);
  if (start == std::string_view::npos) {
    return {};
  }
  const std::size_t end = text.find_last_not_of(kWhitespace);
  return std::string(text.substr(start, end - start + 1));
}

std::string join_asset_path(std::string_view prefix, std::string_view rel) {
  while (!prefix.empty() && prefix.back() == '/') {
    prefix.remove_suffix(1);
  }
  if (prefix.empty()) {
    return std::string(rel);
  }
  std::string out;
  out.reserve(prefix.size() + 1 + rel.size());
  out.append(prefix);
  out.push_back('/');
  out.append(rel);
  return out;
}

bool is_safe_relative_path(std::string_view raw) {
  if (raw.empty() || raw.front() == '/' || raw.front() == '\\') {
    return false;
  }
  if (raw.find('\\') != std::string_view::npos) {
    return false;
  }
  const fs::path path(raw);
  if (path.is_absolute() || path.has_root_path()) {
    return false;
  }
  for (const fs::path& part : path) {
    if (part == ".." || part == "." || part.empty()) {
      return false;
    }
  }
  return true;
}

std::optional<std::string> read_text_file(const fs::path& path) {
  std::error_code ec;
  if (!fs::is_regular_file(path, ec) || ec) {
    return std::nullopt;
  }
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    return std::nullopt;
  }
  return std::string{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

bool write_binary_file(const fs::path& path, std::string_view data) {
  std::error_code ec;
  if (path.has_parent_path()) {
    fs::create_directories(path.parent_path(), ec);
    if (ec) {
      return false;
    }
  }
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  if (!out) {
    return false;
  }
  if (!data.empty()) {
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
  }
  out.flush();
  return static_cast<bool>(out);
}

std::vector<std::string> split_lines(std::string_view text) {
  std::vector<std::string> lines;
  while (!text.empty()) {
    const std::size_t nl = text.find('\n');
    const std::string_view raw = nl == std::string_view::npos ? text : text.substr(0, nl);
    text.remove_prefix(nl == std::string_view::npos ? text.size() : nl + 1);
    std::string line = trim(raw);
    if (!line.empty()) {
      lines.push_back(std::move(line));
    }
  }
  return lines;
}

bool is_cache_complete(const fs::path& pack_dir, const std::vector<std::string>& rel_files) {
  for (const std::string& rel : rel_files) {
    std::error_code ec;
    const fs::path candidate = pack_dir / fs::path(rel);
    if (!fs::is_regular_file(candidate, ec) || ec) {
      return false;
    }
    const std::uintmax_t size = fs::file_size(candidate, ec);
    if (ec || size == 0U) {
      return false;
    }
  }
  return true;
}

} // namespace

PackExtractResult extract_preset_pack(const fs::path& cache_root, std::string_view asset_prefix,
                                      const AssetReader& read_asset) {
  PackExtractResult result;
  if (cache_root.empty()) {
    result.error = "empty cache directory";
    return result;
  }
  if (!read_asset) {
    result.error = "missing asset reader";
    return result;
  }

  const std::optional<std::string> version_raw =
      read_asset(join_asset_path(asset_prefix, kVersionAsset));
  if (!version_raw) {
    result.error = "missing pack_version.txt in assets";
    return result;
  }
  result.version = trim(*version_raw);
  if (result.version.empty()) {
    result.error = "empty pack_version.txt in assets";
    return result;
  }

  const std::optional<std::string> file_list_raw =
      read_asset(join_asset_path(asset_prefix, kFileListAsset));
  if (!file_list_raw) {
    result.error = "missing pack_files.txt in assets";
    return result;
  }

  const std::vector<std::string> rel_files = split_lines(*file_list_raw);
  if (rel_files.empty()) {
    result.error = "pack_files.txt is empty";
    return result;
  }

  std::set<std::string> seen;
  bool has_manifest = false;
  for (const std::string& rel : rel_files) {
    if (!is_safe_relative_path(rel)) {
      result.error = "unsafe path in pack_files.txt: " + rel;
      return result;
    }
    if (!seen.insert(rel).second) {
      result.error = "duplicate path in pack_files.txt: " + rel;
      return result;
    }
    if (rel == kManifestFile) {
      has_manifest = true;
    }
  }
  if (!has_manifest) {
    result.error = "pack_files.txt does not list manifest.json";
    return result;
  }

  const fs::path pack_dir = cache_root / kPackDirName;
  const fs::path stamp_path = pack_dir / kStampFileName;
  const fs::path manifest_path = pack_dir / kManifestFile;
  const fs::path textures_dir = pack_dir / "textures";

  std::error_code ec;
  if (const std::optional<std::string> existing_stamp = read_text_file(stamp_path);
      existing_stamp && trim(*existing_stamp) == result.version &&
      is_cache_complete(pack_dir, rel_files)) {
    result.ok = true;
    result.extracted = false;
    result.pack_dir = pack_dir;
    result.manifest_path = manifest_path;
    if (fs::is_directory(textures_dir, ec) && !ec) {
      result.textures_dir = textures_dir;
    }
    return result;
  }

  const fs::path staging_dir = cache_root / "preset_pack.staging";
  const fs::path backup_dir = cache_root / "preset_pack.old";
  std::error_code cleanup_ec;
  fs::remove_all(staging_dir, cleanup_ec);
  ec.clear();
  fs::create_directories(staging_dir, ec);
  if (ec) {
    result.error = "failed to create staging directory: " + ec.message();
    return result;
  }

  std::size_t written = 0;
  for (const std::string& rel : rel_files) {
    const std::optional<std::string> payload = read_asset(join_asset_path(asset_prefix, rel));
    if (!payload) {
      fs::remove_all(staging_dir, cleanup_ec);
      result.error = "missing asset file: " + rel;
      return result;
    }
    if (!write_binary_file(staging_dir / fs::path(rel), *payload)) {
      fs::remove_all(staging_dir, cleanup_ec);
      result.error = "failed to write extracted file: " + rel;
      return result;
    }
    ++written;
  }

  if (!write_binary_file(staging_dir / kStampFileName, result.version + "\n")) {
    fs::remove_all(staging_dir, cleanup_ec);
    result.error = "failed to write pack version stamp";
    return result;
  }

  fs::remove_all(backup_dir, cleanup_ec);
  ec.clear();
  const bool had_existing = fs::exists(pack_dir, ec);
  ec.clear();
  if (had_existing) {
    fs::rename(pack_dir, backup_dir, ec);
    if (ec) {
      const std::string rotate_err = ec.message();
      fs::remove_all(staging_dir, cleanup_ec);
      result.error = "failed to rotate existing preset pack: " + rotate_err;
      return result;
    }
  }

  fs::rename(staging_dir, pack_dir, ec);
  if (ec) {
    const std::string rename_err = ec.message();
    if (had_existing) {
      std::error_code restore_ec;
      fs::rename(backup_dir, pack_dir, restore_ec);
    }
    fs::remove_all(staging_dir, cleanup_ec);
    result.error = "failed to activate extracted preset pack: " + rename_err;
    return result;
  }

  if (had_existing) {
    fs::remove_all(backup_dir, cleanup_ec);
  }

  result.ok = true;
  result.extracted = true;
  result.pack_dir = pack_dir;
  result.manifest_path = manifest_path;
  result.files_written = written;
  ec.clear();
  if (fs::is_directory(textures_dir, ec) && !ec) {
    result.textures_dir = textures_dir;
  }
  return result;
}

} // namespace spectrae::hosts::android
