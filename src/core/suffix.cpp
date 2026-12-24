#include "core/suffix.h"

#include <windows.h>

#include "core/text.h"

namespace howl {

void PublicSuffixes::Load(std::string_view text) {
  for (auto raw : Split(text, '\n')) {
    auto line = Trim(raw);
    if (line.empty() || line.starts_with("//")) continue;
    line = line.substr(0, line.find_first_of(" \t"));
    StringSet* set = &rules_;
    if (line.starts_with("*.")) {
      set = &wildcards_;
      line.remove_prefix(2);
    } else if (line.starts_with("!")) {
      set = &exceptions_;
      line.remove_prefix(1);
    }
    bool ascii = true;
    for (char c : line) ascii &= (c & 0x80) == 0;
    if (ascii) {
      set->emplace(line);
      continue;
    }
    wchar_t buf[256];
    std::wstring wide = Widen(line);
    int n = IdnToAscii(0, wide.c_str(), (int)wide.size(), buf, 256);
    if (n > 0) set->insert(Lower(Narrow({buf, (size_t)n})));
  }
}

size_t PublicSuffixes::SuffixLength(std::string_view host) const {
  // Walk from the full host towards the TLD, so the first match is the longest rule.
  for (std::string_view s = host;;) {
    size_t dot = s.find('.');
    if (exceptions_.contains(s)) return dot == s.npos ? 0 : s.size() - dot - 1;
    if (rules_.contains(s)) return s.size();
    if (dot == s.npos) return 0;
    std::string_view parent = s.substr(dot + 1);
    if (wildcards_.contains(parent)) return s.size();
    s = parent;
  }
}

std::string_view PublicSuffixes::RegistrableDomain(std::string_view host) const {
  if (IsIpAddress(host)) return host;
  size_t suffix = SuffixLength(host);
  if (!suffix) {
    size_t dot = host.rfind('.');
    if (dot == host.npos) return host;
    suffix = host.size() - dot - 1;
  }
  if (suffix >= host.size()) return host;
  size_t dot = host.rfind('.', host.size() - suffix - 2);
  return dot == host.npos ? host : host.substr(dot + 1);
}

bool IsIpAddress(std::string_view host) {
  if (host.starts_with('[')) return host.ends_with(']');
  auto parts = Split(host, '.');
  if (parts.size() != 4) return false;
  for (auto p : parts) {
    if (p.empty() || p.size() > 3) return false;
    int v = 0;
    for (char c : p) {
      if (!IsDigit(c)) return false;
      v = v * 10 + c - '0';
    }
    if (v > 255) return false;
  }
  return true;
}

}  // namespace howl
