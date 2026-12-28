#include "file_io.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <span>
#include <string>
#include <system_error>
#include <vector>

namespace spectrae::adapters::preset_manifest {
namespace fs = std::filesystem;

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

} // namespace spectrae::adapters::preset_manifest
