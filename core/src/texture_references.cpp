#include "core/texture_references.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace spectrae::core {
namespace {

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

std::vector<std::string> extract_texture_references(std::string_view milk_text) {
  std::set<std::string> refs;
  std::string lower(milk_text);
  std::transform(lower.begin(), lower.end(), lower.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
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

} // namespace spectrae::core
