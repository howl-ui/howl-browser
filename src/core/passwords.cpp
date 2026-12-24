#include "core/passwords.h"

#include <windows.h>

#include <bcrypt.h>
#include <sodium.h>

#include <algorithm>
#include <stdexcept>
#include <vector>

#include "core/address.h"
#include "core/text.h"

namespace howl {

std::string LoginOrigin(std::string_view address, const PublicSuffixes& suffixes) {
  Address parsed = ParseAddress(address, suffixes);
  if (parsed.kind != AddressKind::Url) return {};
  auto parts = SplitUrl(parsed.text);
  if (!parts || (parts->scheme != "https" && parts->scheme != "http") || parts->host.empty()) return {};
  bool ascii = std::all_of(parts->host.begin(), parts->host.end(), [](char c) { return (c & 0x80) == 0; });
  if (ascii) return OriginOf(parsed.text);
  // ParseAddress converts bare hosts only; with an explicit scheme the host is still Unicode.
  Address host = ParseAddress(parts->host + "/", suffixes);
  std::string plain = host.kind == AddressKind::Url ? HostOf(host.text) : std::string();
  if (plain.empty()) return {};
  return OriginOf(parts->scheme + "://" + plain + (parts->port.empty() ? "" : ":" + parts->port));
}

bool LoginMatches(std::string_view login_origin, bool siblings, std::string_view page_origin,
                  const PublicSuffixes& suffixes) {
  if (login_origin.empty() || page_origin.empty()) return false;
  if (login_origin == page_origin) return true;
  if (!siblings) return false;
  auto login = SplitUrl(login_origin), page = SplitUrl(page_origin);
  if (!login || !page || login->scheme != page->scheme || login->port != page->port) return false;
  for (auto& host : {login->host, page->host}) {
    // Under github.io or co.uk every name belongs to someone else, and an unknown ending says
    // nothing about who owns what.
    size_t suffix = suffixes.SuffixLength(host);
    if (IsIpAddress(host) || suffix == 0 || suffix >= host.size()) return false;
  }
  return suffixes.RegistrableDomain(login->host) == suffixes.RegistrableDomain(page->host);
}

SecureBytes GeneratePassword(const GeneratorOptions& o) {
  if (o.length < 8 || o.length > 128) throw std::invalid_argument("length must be between 8 and 128");
  std::vector<std::string_view> classes;
  if (o.lower) classes.push_back("abcdefghijklmnopqrstuvwxyz");
  if (o.upper) classes.push_back("ABCDEFGHIJKLMNOPQRSTUVWXYZ");
  if (o.digits) classes.push_back("0123456789");
  if (o.symbols) classes.push_back("!#$%&()*+,-./:;<=>?@[]^_{|}~");
  if (classes.empty()) throw std::invalid_argument("choose at least one kind of character");
  std::string all;
  for (auto c : classes) all += c;
  SecureBytes out((size_t)o.length);
  for (;;) {
    // randombytes_uniform rejects values that would favour some characters. Drawing the whole
    // password again when a class is missing keeps the remaining ones equally likely, which
    // placing one character of each class by hand would not.
    for (size_t i = 0; i < out.size(); i++) out.data()[i] = (unsigned char)all[randombytes_uniform((uint32_t)all.size())];
    if (std::all_of(classes.begin(), classes.end(),
                    [&](std::string_view c) { return out.view().find_first_of(c) != std::string_view::npos; }))
      return out;
  }
}

SecureBytes GeneratePassphrase(int words, std::string_view word_list) {
  if (words < 4 || words > 12) throw std::invalid_argument("a passphrase has 4 to 12 words");
  std::vector<std::string_view> list;
  for (auto line : Split(word_list, '\n')) {
    line = Trim(line);
    if (size_t tab = line.find('\t'); tab != line.npos) list.push_back(line.substr(tab + 1));
  }
  if (list.size() != 7776) throw std::invalid_argument("the word list is damaged");
  SecureBytes out((size_t)words * 16);  // the longest word has 9 letters
  size_t used = 0;
  for (int i = 0; i < words; i++) {
    if (i) out.data()[used++] = '-';
    auto word = list[randombytes_uniform((uint32_t)list.size())];
    memcpy(out.data() + used, word.data(), word.size());
    used += word.size();
  }
  out.Shrink(used);
  return out;
}

bool IsWeakPassword(std::string_view p) {
  if (p.size() < 10) return true;
  int classes = 0, distinct = 0, runs = 0;
  bool seen[256] = {}, lower = false, upper = false, digit = false, other = false;
  for (size_t i = 0; i < p.size(); i++) {
    unsigned char c = (unsigned char)p[i];
    if (!seen[c]) distinct++;
    seen[c] = true;
    if (c >= 'a' && c <= 'z') lower = true;
    else if (c >= 'A' && c <= 'Z') upper = true;
    else if (IsDigit(c)) digit = true;
    else other = true;
    if (i) {
      int step = c - (unsigned char)p[i - 1];
      if (step >= -1 && step <= 1) runs++;  // aaaa, 1234, dcba
    }
  }
  sodium_memzero(seen, sizeof seen);
  classes = lower + upper + digit + other;
  if (distinct < 6 || runs * 2 >= (int)p.size()) return true;
  if (classes == 1 && p.size() < 16) return true;
  if (classes == 2 && p.size() < 12) return true;
  // "Password2024!" and friends meet every length and character rule.
  static const char* const kCommon[] = {"password", "passwort", "qwerty", "azerty", "letmein", "welcome", "iloveyou",
                                        "admin",    "monkey",   "dragon", "football", "sunshine", "master"};
  for (std::string_view word : kCommon) {
    auto it = std::search(p.begin(), p.end(), word.begin(), word.end(),
                          [](char a, char b) { return (a >= 'A' && a <= 'Z' ? a + 32 : a) == b; });
    if (it != p.end() && p.size() < word.size() + 8) return true;
  }
  return false;
}

BreachQuery::BreachQuery(std::string_view password) {
  unsigned char hash[20];
  if (BCryptHash(BCRYPT_SHA1_ALG_HANDLE, nullptr, 0, (PUCHAR)password.data(), (ULONG)password.size(), hash, sizeof hash) < 0)
    throw std::runtime_error("SHA-1 is not available");
  char hex[41];
  sodium_bin2hex(hex, sizeof hex, hash, sizeof hash);
  for (char& c : hex)
    if (c >= 'a' && c <= 'f') c -= 32;
  memcpy(prefix, hex, 5);
  prefix[5] = 0;
  memcpy(suffix, hex + 5, 36);
  sodium_memzero(hash, sizeof hash);
  sodium_memzero(hex, sizeof hex);
}
BreachQuery::~BreachQuery() { sodium_memzero(this, sizeof *this); }

int BreachCount(std::string_view response, const BreachQuery& query) {
  for (auto line : Split(response, '\n')) {
    line = Trim(line);
    if (line.size() < 37 || line[35] != ':' || line.substr(0, 35) != std::string_view(query.suffix, 35)) continue;
    int count = 0;
    for (char c : line.substr(36, 9))
      if (IsDigit(c)) count = count * 10 + c - '0';
    return count;  // padding entries have a count of 0
  }
  return 0;
}

}  // namespace howl
