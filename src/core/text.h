#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace howl {

std::string Narrow(std::wstring_view s);
std::wstring Widen(std::string_view s);
std::string Lower(std::string_view s);  // ASCII only
std::string_view Trim(std::string_view s);
std::vector<std::string_view> Split(std::string_view s, char sep);
std::string Base64(const void* data, size_t size);
std::string PercentEncode(std::string_view s);        // everything but unreserved characters
std::string PercentDecodeUtf8(std::string_view s);    // undecodable sequences stay encoded
std::string HashHex(const void* data, size_t size);   // FNV-1a 64, for cache keys only
int64_t NowMs();                                      // Unix time in milliseconds

inline bool IsAlnum(char c) {
  return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}
inline bool IsDigit(char c) { return c >= '0' && c <= '9'; }

}  // namespace howl
