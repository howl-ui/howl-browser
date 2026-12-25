#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace howl {

// The newest published version, from GitHub's description of it.
struct Release {
  std::string version;  // "1.2.3"
  std::string sha256;   // of the program, 64 lower-case digits
  int64_t size = 0;
};

inline constexpr char kProgramAsset[] = "HowlBrowser.exe";

// Nothing unless the tag is exactly "v1.2.3" and the program is there with its checksum.
std::optional<Release> ParseRelease(std::string_view json);
bool IsNewer(std::string_view version, std::string_view than);  // false if either is not "1.2.3"
// Whether a download is the program that `release` describes.
bool Matches(std::string_view program, const Release& release);

}  // namespace howl
