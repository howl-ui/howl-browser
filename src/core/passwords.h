#pragma once
#include <string>
#include <string_view>

#include "core/secret.h"
#include "core/suffix.h"

namespace howl {

// ---- Which site a login belongs to

// The origin a login is stored under: "example.com/login" -> "https://example.com". Hosts end up
// in punycode, so a lookalike in another script is a different origin. "" when it is not a site.
std::string LoginOrigin(std::string_view address, const PublicSuffixes& suffixes);

// Exact scheme, host and port. With `siblings`, any host under the same registrable domain is
// accepted too, with the scheme and port still exact.
bool LoginMatches(std::string_view login_origin, bool siblings, std::string_view page_origin,
                  const PublicSuffixes& suffixes);

// ---- Generator

struct GeneratorOptions {
  int length = 20;  // 8 to 128
  bool lower = true, upper = true, digits = true, symbols = true;
};
// Every string that contains all chosen classes is equally likely. Throws std::invalid_argument.
SecureBytes GeneratePassword(const GeneratorOptions& options);
// `word_list` is the EFF large list: "11111<tab>abacus" per line. 4 to 12 words.
SecureBytes GeneratePassphrase(int words, std::string_view word_list);

// ---- Judging

// A rough check for short, repetitive or very common passwords. It finds bad ones; it does not
// prove that the rest are good.
bool IsWeakPassword(std::string_view password);

// Have I Been Pwned: only `prefix` ever leaves the computer.
struct BreachQuery {
  char prefix[6];   // 5 hex digits of the SHA-1 hash
  char suffix[36];  // the other 35
  explicit BreachQuery(std::string_view password);
  ~BreachQuery();
};
int BreachCount(std::string_view response, const BreachQuery& query);

}  // namespace howl
