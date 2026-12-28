#include "import_validation.hpp"

#include "adapters/preset_manifest/preset_import_export.hpp"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace spectrae::adapters::preset_manifest {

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

bool is_safe_relative_manifest_path(const std::filesystem::path& rel) {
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

} // namespace spectrae::adapters::preset_manifest
