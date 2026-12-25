#include "core/update.h"

#include <sodium.h>

#include <algorithm>
#include <array>
#include <nlohmann/json.hpp>

#include "core/secret.h"
#include "core/text.h"

namespace howl {

using nlohmann::json;

static std::optional<std::array<int, 3>> ParseVersion(std::string_view text) {
  auto parts = Split(text, '.');
  if (parts.size() != 3) return {};
  std::array<int, 3> out{};
  for (size_t i = 0; i < 3; i++) {
    if (parts[i].empty() || parts[i].size() > 5 || !std::all_of(parts[i].begin(), parts[i].end(), IsDigit)) return {};
    for (char c : parts[i]) out[i] = out[i] * 10 + (c - '0');
  }
  return out;
}

bool IsNewer(std::string_view version, std::string_view than) {
  auto a = ParseVersion(version), b = ParseVersion(than);
  return a && b && *a > *b;
}

static std::string Text(const json& j, const char* key) {
  auto it = j.find(key);
  return it != j.end() && it->is_string() ? it->get<std::string>() : std::string();
}

std::optional<Release> ParseRelease(std::string_view text) {
  json j = json::parse(text, nullptr, false);
  if (!j.is_object()) return {};
  std::string tag = Text(j, "tag_name");
  auto assets = j.find("assets");
  if (!tag.starts_with("v") || !ParseVersion(std::string_view(tag).substr(1)) || assets == j.end() || !assets->is_array()) return {};
  for (auto& asset : *assets) {
    if (!asset.is_object() || Text(asset, "name") != kProgramAsset) continue;
    std::string digest = Text(asset, "digest");
    auto size = asset.find("size");
    if (!digest.starts_with("sha256:") || size == asset.end() || !size->is_number_integer()) return {};
    Release out{tag.substr(1), digest.substr(7), size->get<int64_t>()};
    bool hex = std::all_of(out.sha256.begin(), out.sha256.end(), [](char c) { return IsDigit(c) || (c >= 'a' && c <= 'f'); });
    if (out.sha256.size() != 64 || !hex || out.size <= 0) return {};
    return out;
  }
  return {};
}

bool Matches(std::string_view program, const Release& release) {
  if (!program.starts_with("MZ") || (int64_t)program.size() != release.size) return false;
  unsigned char hash[crypto_hash_sha256_BYTES];
  crypto_hash_sha256(hash, reinterpret_cast<const unsigned char*>(program.data()), program.size());
  return ToHex(hash) == release.sha256;
}

}  // namespace howl
