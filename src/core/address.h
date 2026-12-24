#pragma once
#include <optional>
#include <string>
#include <string_view>

#include "core/suffix.h"

namespace howl {

struct UrlParts {
  std::string scheme;  // lowercase, without ':'
  std::string host;    // lowercase; brackets kept for IPv6
  std::string port;
  std::string rest;    // path, query and fragment
};
std::optional<UrlParts> SplitUrl(std::string_view url);  // hierarchical URLs only
std::string HostOf(std::string_view url);                // "" when there is none
std::string OriginOf(std::string_view url);              // "https://host[:port]"

enum class AddressKind { Empty, Url, Search };
struct Address {
  AddressKind kind = AddressKind::Empty;
  std::string text;             // the URL to load, or the search terms
  bool scheme_guessed = false;  // https was assumed; http is worth one retry
};
Address ParseAddress(std::string_view input, const PublicSuffixes& suffixes);

// Fills "%s" in a search template with the encoded terms.
std::string SearchUrl(std::string_view url_template, std::string_view terms);

}  // namespace howl
