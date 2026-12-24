#pragma once
#include <string>
#include <string_view>
#include <unordered_set>

namespace howl {

struct StringHash {
  using is_transparent = void;
  size_t operator()(std::string_view s) const { return std::hash<std::string_view>{}(s); }
};
using StringSet = std::unordered_set<std::string, StringHash, std::equal_to<>>;

// Mozilla's Public Suffix List. Hosts are lowercase and in punycode.
class PublicSuffixes {
 public:
  void Load(std::string_view text);
  // Length of the public suffix of `host`, or 0 when only the implicit "*" rule applies.
  size_t SuffixLength(std::string_view host) const;
  // "a.b.example.co.uk" -> "example.co.uk". IP addresses and bare suffixes return unchanged.
  std::string_view RegistrableDomain(std::string_view host) const;

 private:
  StringSet rules_, wildcards_, exceptions_;
};

bool IsIpAddress(std::string_view host);  // dotted IPv4 or bracketed IPv6

}  // namespace howl
