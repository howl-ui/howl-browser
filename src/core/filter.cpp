#include "core/filter.h"

#include <algorithm>
#include <array>
#include <bit>

#include "core/address.h"
#include "core/text.h"

namespace howl {

namespace {

constexpr uint32_t kAnySubresource = kOther | kScript | kImage | kStylesheet | kXhr | kSubdocument |
                                     kFont | kMedia | kWebsocket | kPing | kObject;
constexpr uint32_t kNoToken = 0;  // rules that cannot be indexed

bool TokenChar(char c) { return IsAlnum(c) || c == '%'; }

uint32_t HashToken(std::string_view s) {
  uint32_t h = 2166136261u;
  for (unsigned char c : s) h = (h ^ (c >= 'A' && c <= 'Z' ? c + 32 : c)) * 16777619u;
  return h ? h : 1;
}

// Calls f(start, end) for each word of `s`, until it returns false.
template <class F>
void EachWord(std::string_view s, F&& f) {
  for (size_t i = 0; i < s.size();) {
    if (!TokenChar(s[i])) {
      i++;
      continue;
    }
    size_t start = i;
    while (i < s.size() && TokenChar(s[i])) i++;
    if (!f(start, i)) return;
  }
}

template <class F>
void EachPart(std::string_view s, char separator, F&& f) {
  for (;;) {
    size_t end = s.find(separator);
    f(s.substr(0, end));
    if (end == s.npos) return;
    s.remove_prefix(end + 1);
  }
}

// Domains are hashed from their end, so that one pass over a host yields the hash of each parent.
constexpr uint64_t kDomainSeed = 14695981039346656037ull;
uint64_t HashDomainStep(uint64_t h, char c) {
  return (h ^ (unsigned char)(c >= 'A' && c <= 'Z' ? c + 32 : c)) * 1099511628211ull;
}
uint64_t HashDomain(std::string_view s) {
  uint64_t h = kDomainSeed;
  for (size_t i = s.size(); i--;) h = HashDomainStep(h, s[i]);
  return h;
}

bool IsSeparator(char c) { return !IsAlnum(c) && c != '_' && c != '-' && c != '.' && c != '%'; }

bool HostMatches(std::string_view host, std::string_view domain) {
  if (host.size() == domain.size()) return host == domain;
  return host.size() > domain.size() && host.ends_with(domain) && host[host.size() - domain.size() - 1] == '.';
}

// Matches `p` at exactly text[t...]. '*' spans anything, '^' is one separator or the end.
bool MatchHere(std::string_view p, std::string_view text, size_t t, bool to_end) {
  size_t i = 0, star = std::string_view::npos, mark = 0;
  for (;;) {
    if (i == p.size()) {
      if (!to_end || t == text.size()) return true;
    } else if (p[i] == '*') {
      star = ++i;
      mark = t;
      continue;
    } else if (t < text.size()) {
      if (p[i] == '^' ? IsSeparator(text[t]) : p[i] == text[t]) {
        i++;
        t++;
        continue;
      }
    } else if (p[i] == '^') {
      i++;
      continue;
    }
    if (star == std::string_view::npos || mark >= text.size()) return false;
    i = star;
    t = ++mark;
  }
}

// The longest text that every match of the expression contains, in lowercase, or "". Searching for
// it first spares almost every URL the expression itself, which is a hundred times slower.
std::string RequiredText(std::string_view e) {
  std::string best, run;
  auto end_run = [&] {
    if (run.size() > best.size()) best = run;
    run.clear();
  };
  int depth = 0;
  for (size_t i = 0; i < e.size(); i++) {
    char c = e[i];
    if (c == '\\') {
      if (++i == e.size()) return {};
      c = e[i];
      if (c == 'x' || c == 'u' || c == 'c') return {};  // codes of characters
      if (IsAlnum(c)) end_run();
      else if (!depth) run += c;
    } else if (c == '[') {
      end_run();
      for (i++; i < e.size() && e[i] != ']'; i++)
        if (e[i] == '\\') i++;
    } else if (c == '(') {
      end_run();
      depth++;
    } else if (c == ')') {
      depth--;
    } else if (depth) {
      continue;  // may be optional or one of several
    } else if (c == '|') {
      return {};
    } else if (c == '?' || c == '*' || c == '{') {  // the character before may be missing
      if (!run.empty()) run.pop_back();
      end_run();
      if (c == '{') i = (std::min)(e.find('}', i), e.size());
    } else if (c == '+' || c == '^' || c == '$' || c == '.' || (c & 0x80)) {
      end_run();
    } else {
      run += c;
    }
  }
  end_run();
  return Lower(best);
}

uint32_t TypeOption(std::string_view name) {
  if (name == "script") return kScript;
  if (name == "image") return kImage;
  if (name == "stylesheet" || name == "css") return kStylesheet;
  if (name == "xmlhttprequest" || name == "xhr") return kXhr;
  if (name == "subdocument" || name == "frame") return kSubdocument;
  if (name == "font") return kFont;
  if (name == "media") return kMedia;
  if (name == "websocket") return kWebsocket;
  if (name == "ping" || name == "beacon") return kPing;
  if (name == "object") return kObject;
  if (name == "other") return kOther;
  if (name == "document" || name == "doc") return kDocument;
  if (name == "popup") return kPopup;
  return 0;
}

}  // namespace

struct FilterEngine::Request {
  std::string_view url, lower, source_host;
  size_t host_begin, host_end;
  ResourceType type;
  // Worked out when the first rule asks.
  int third_party = -1;
  int parents = -1;
  uint64_t parent_hashes[64];  // the source host and its parents, the shortest first
};

FilterEngine::FilterEngine(std::shared_ptr<const PublicSuffixes> suffixes, std::initializer_list<std::string_view> lists)
    : suffixes_(std::move(suffixes)), limits_(1), regexes_(1) {
  size_t size = 0;
  for (auto list : lists) size += list.size();
  text_.reserve(size);
  rules_.reserve(size / 28);
  for (auto list : lists) AddList(list);
  Build();
}

uint32_t FilterEngine::Keep(std::string_view text) {
  uint32_t at = (uint32_t)text_.size();
  text_ += text;
  return at;
}

void FilterEngine::AddList(std::string_view text) {
  EachPart(text, '\n', [&](std::string_view raw) {
    auto line = Trim(raw);
    if (line.empty() || line[0] == '!' || line[0] == '[' || line.size() > 60000) return;
    // Element hiding uses "##" and "#@#"; "#?#", "#$#" and friends are not plain CSS.
    size_t hash = line.find('#');
    if (hash != line.npos && hash + 1 < line.size()) {
      std::string_view tail = line.substr(hash);
      if (tail.starts_with("##")) return AddHiding(line.substr(0, hash), tail.substr(2), false);
      if (tail.starts_with("#@#")) return AddHiding(line.substr(0, hash), tail.substr(3), true);
      if (tail.starts_with("#?#") || tail.starts_with("#$#") || tail.starts_with("#@?#") || tail.starts_with("#@$#")) return;
    }
    AddRule(line);
  });
}

void FilterEngine::AddHiding(std::string_view domains, std::string_view selector, bool exception) {
  if (domains.empty() || selector.empty() || selector.starts_with("+js(")) return;
  // Braces could close the generated rule and start another one.
  if (selector.find_first_of("{}") != selector.npos) return;
  std::string excluded;
  EachPart(domains, ',', [&](std::string_view d) {
    d = Trim(d);
    if (d.starts_with('~')) excluded += (excluded.empty() ? "" : ",") + Lower(d.substr(1));
  });
  Hiding hiding{};
  hiding.selector = Keep(selector);
  hiding.selector_length = (uint16_t)selector.size();
  hiding.excluded = Keep(excluded);
  hiding.excluded_length = (uint16_t)excluded.size();
  EachPart(domains, ',', [&](std::string_view d) {
    d = Trim(d);
    if (d.empty() || d.starts_with('~')) return;
    hiding.hash = (uint32_t)HashDomain(d);
    hiding.domain = Keep(Lower(d));
    hiding.domain_length = (uint16_t)d.size();
    (exception ? unhiding_ : hiding_).push_back(hiding);
  });
}

void FilterEngine::AddRule(std::string_view line) {
  Rule rule;
  if (line.starts_with("@@")) {
    rule.flags |= kException;
    line.remove_prefix(2);
  }

  std::string_view options;
  bool is_regex = false;
  if (line.size() > 2 && line[0] == '/') {
    size_t close = line.rfind('/');
    if (close > 0 && (close + 1 == line.size() || line[close + 1] == '$')) {
      is_regex = close > 1 && line.find_first_of("\\[(+|{", 1) < close;
      if (is_regex) {
        if (close + 1 < line.size()) options = line.substr(close + 2);
        line = line.substr(1, close - 1);
      }
    }
  }
  if (!is_regex) {
    size_t dollar = line.rfind('$');
    if (dollar != line.npos && dollar + 1 < line.size() && (IsAlnum(line[dollar + 1]) || line[dollar + 1] == '~')) {
      options = line.substr(dollar + 1);
      line = line.substr(0, dollar);
    }
  }

  uint32_t include = 0, exclude = 0;
  bool known = true;
  std::string_view domains;
  if (!options.empty()) {
    EachPart(options, ',', [&](std::string_view option) {
      option = Trim(option);
      bool negated = option.starts_with('~');
      if (negated) option.remove_prefix(1);
      size_t eq = option.find('=');
      std::string name = Lower(option.substr(0, eq));  // short enough to need no allocation
      if (uint32_t type = TypeOption(name)) {
        (negated ? exclude : include) |= type;
      } else if (name == "third-party" || name == "3p") {
        rule.flags = rule.flags & ~(kThirdParty | kFirstParty) | (negated ? kFirstParty : kThirdParty);
      } else if (name == "first-party" || name == "1p") {
        rule.flags = rule.flags & ~(kThirdParty | kFirstParty) | (negated ? kThirdParty : kFirstParty);
      } else if (name == "match-case") {
        rule.flags |= kMatchCase;
      } else if (name == "important") {
        rule.flags |= kImportant;
      } else if (name == "all") {
        include |= kAnySubresource | kDocument | kPopup;
      } else if ((name == "domain" || name == "from") && eq != option.npos) {
        domains = option.substr(eq + 1);
      } else {
        known = false;  // csp, redirect, removeparam, generichide...: applying it as a plain block would be wrong
      }
    });
  }
  rule.types = (uint16_t)((include ? include : kAnySubresource) & ~exclude);
  if (!known || !rule.types) return;

  Limits limits{(uint32_t)domains_.size()};
  if (!domains.empty())
    EachPart(domains, '|', [&](std::string_view d) {
      bool not_there = d.starts_with('~');
      if (not_there) d.remove_prefix(1);
      if (d.empty()) return;
      domains_.push_back(HashDomain(d) << 1 | (not_there ? 1 : 0));
      limits.only |= !not_there;
    });
  limits.count = (uint32_t)domains_.size() - limits.first;
  auto keep_limits = [&] {
    if (!limits.count) return;
    std::sort(domains_.begin() + limits.first, domains_.end());
    rule.limits = (uint32_t)limits_.size();
    limits_.push_back(limits);
  };

  if (is_regex) {
    try {
      auto flags = std::regex::ECMAScript | std::regex::optimize;
      if (!(rule.flags & kMatchCase)) flags |= std::regex::icase;
      regexes_.push_back({std::regex(line.begin(), line.end(), flags), RequiredText(line)});
    } catch (const std::regex_error&) {
      return domains_.resize(limits.first);
    }
    rule.regex = (uint16_t)(regexes_.size() - 1);
    keep_limits();
    rules_.push_back(rule);
    return;
  }

  if (line.starts_with("||")) {
    rule.flags |= kHostAnchor;
    line.remove_prefix(2);
  } else if (line.starts_with('|')) {
    rule.flags |= kStartAnchor;
    line.remove_prefix(1);
  }
  if (line.ends_with('|')) {
    rule.flags |= kEndAnchor;
    line.remove_suffix(1);
  }
  while (!(rule.flags & (kHostAnchor | kStartAnchor)) && line.starts_with('*')) line.remove_prefix(1);
  while (!(rule.flags & kEndAnchor) && line.ends_with('*')) line.remove_suffix(1);
  // A pattern this short with no other limit would block most of the web.
  if (line.size() < 2 && !limits.only && !(rule.flags & kException)) return domains_.resize(limits.first);
  rule.pattern = Keep(line);
  rule.length = (uint16_t)line.size();
  if (!(rule.flags & kMatchCase))
    for (size_t i = rule.pattern; i < text_.size(); i++)
      if (text_[i] >= 'A' && text_[i] <= 'Z') text_[i] += 32;
  keep_limits();
  rules_.push_back(rule);
}

// Files each rule under its rarest word, so a lookup touches few candidates.
void FilterEngine::Build() {
  std::vector<uint32_t> frequency(1 << 18);  // words that share a counter only make a choice worse
  for (auto& rule : rules_) {
    auto pattern = Text(rule.pattern, rule.length);
    EachWord(pattern, [&](size_t start, size_t end) {
      frequency[HashToken(pattern.substr(start, end - start)) & (frequency.size() - 1)]++;
      return true;
    });
  }
  std::array<uint32_t, 2> size{}, open{};
  for (auto& rule : rules_) {
    rule.token = BestToken(rule, frequency);
    size[(rule.flags & kException) != 0]++;
    open[(rule.flags & kException) != 0] += rule.token == kNoToken;
  }
  frequency = {};
  block_.end = allow_.begin = size[0];
  allow_.end = size[0] + size[1];
  std::array<uint32_t, 2> next_open{0, size[0]};
  int which = 0;
  for (Index* index : {&block_, &allow_}) {
    index->slots.resize(std::bit_ceil((size_t)(size[which] - open[which]) * 3 / 2 + 1));
    for (auto& rule : rules_)
      if (rule.token != kNoToken && ((rule.flags & kException) != 0) == (which == 1)) {
        auto& slot = index->Find(rule.token);
        slot.token = rule.token;
        slot.first++;  // a count at first
      }
    uint32_t at = index->tokens_begin = index->begin + open[which];
    for (auto& slot : index->slots) slot.first = (at += slot.first);  // now the end of its rules
    which++;
  }
  std::vector<Rule> sorted(rules_.size());
  for (auto& rule : rules_) {
    bool exception = (rule.flags & kException) != 0;
    if (rule.token == kNoToken) sorted[next_open[exception]++] = rule;
    else sorted[--(exception ? allow_ : block_).Find(rule.token).first] = rule;
  }
  rules_ = std::move(sorted);

  for (auto* list : {&hiding_, &unhiding_}) {
    std::stable_sort(list->begin(), list->end(), [](const Hiding& a, const Hiding& b) { return a.hash < b.hash; });
    list->shrink_to_fit();
  }
  text_.shrink_to_fit();
  limits_.shrink_to_fit();
  domains_.shrink_to_fit();
}

uint32_t FilterEngine::BestToken(const Rule& rule, const std::vector<uint32_t>& frequency) const {
  auto p = Text(rule.pattern, rule.length);
  uint32_t best = kNoToken, best_count = UINT32_MAX;
  EachWord(p, [&](size_t start, size_t end) {
    // The URL's word must equal this one, so both of its edges have to be fixed by the pattern.
    bool left = start > 0 ? p[start - 1] != '*' : rule.flags & (kHostAnchor | kStartAnchor);
    bool right = end < p.size() ? p[end] != '*' : rule.flags & kEndAnchor;
    if (!left || !right) return true;
    uint32_t token = HashToken(p.substr(start, end - start));
    uint32_t count = frequency[token & (frequency.size() - 1)];
    if (count < best_count) {
      best = token;
      best_count = count;
    }
    return true;
  });
  return best;
}

bool FilterEngine::InDomains(const Limits& limits, Request& r) const {
  if (r.parents < 0) {
    r.parents = 0;
    uint64_t h = kDomainSeed;
    auto host = r.source_host;
    for (size_t i = host.size(); i--;) {
      h = HashDomainStep(h, host[i]);
      if ((i == 0 || host[i - 1] == '.') && r.parents < (int)std::size(r.parent_hashes)) r.parent_hashes[r.parents++] = h;
    }
  }
  // The most specific entry wins: domain=example.com|~shop.example.com
  auto begin = domains_.begin() + limits.first, end = begin + limits.count;
  for (int i = r.parents; i--;) {
    auto it = std::lower_bound(begin, end, r.parent_hashes[i] << 1);
    if (it != end && *it >> 1 == (r.parent_hashes[i] << 1) >> 1) return !(*it & 1);
  }
  return !limits.only;
}

bool FilterEngine::Matches(const Rule& rule, Request& r) const {
  if (!(rule.types & r.type)) return false;
  // Rules without a token are tried on every URL, and most of them are for a few sites only.
  if (rule.limits && rule.token == kNoToken && !InDomains(limits_[rule.limits], r)) return false;
  if (!rule.regex) {
    std::string_view text = rule.flags & kMatchCase ? r.url : r.lower;
    std::string_view p = Text(rule.pattern, rule.length);
    bool to_end = rule.flags & kEndAnchor, found = false;
    if (rule.flags & kStartAnchor) {
      found = MatchHere(p, text, 0, to_end);
    } else if (rule.flags & kHostAnchor) {
      for (size_t at = r.host_begin; at < r.host_end && !found; at++)
        if (at == r.host_begin || text[at - 1] == '.') found = MatchHere(p, text, at, to_end);
    } else if (p.empty()) {
      found = true;
    } else if (!to_end && p.find_first_of("*^") == p.npos) {
      found = text.find(p) != text.npos;
    } else {
      for (size_t at = 0; at < text.size() && !found; at++) {
        if (p[0] != '^' && p[0] != '*') {
          at = text.find(p[0], at);
          if (at == text.npos) break;
        }
        found = MatchHere(p, text, at, to_end);
      }
    }
    if (!found) return false;
  } else if (r.lower.find(regexes_[rule.regex].literal) == r.lower.npos) {
    return false;
  }
  if (rule.limits && rule.token != kNoToken && !InDomains(limits_[rule.limits], r)) return false;
  if (rule.flags & (kThirdParty | kFirstParty)) {
    if (r.third_party < 0) {
      std::string_view host = r.lower.substr(r.host_begin, r.host_end - r.host_begin);
      if (!host.starts_with('[')) host = host.substr(0, host.find(':'));
      r.third_party = suffixes_->RegistrableDomain(host) != suffixes_->RegistrableDomain(r.source_host);
    }
    if ((rule.flags & kThirdParty) != 0 != (r.third_party == 1)) return false;
  }
  if (!rule.regex) return true;
  if (r.url.size() > 2048) return false;  // std::regex recurses per character
  try {
    return std::regex_search(r.url.begin(), r.url.end(), regexes_[rule.regex].regex);
  } catch (const std::regex_error&) {
    return false;
  }
}

bool FilterEngine::AnyMatch(const Index& index, Request& r, bool important) const {
  auto matches = [&](const Rule& rule) { return (!important || rule.flags & kImportant) && Matches(rule, r); };
  bool found = false;
  EachWord(r.lower, [&](size_t start, size_t end) {
    uint32_t token = HashToken(r.lower.substr(start, end - start));
    auto& slot = index.Find(token);
    if (!slot.token) return true;
    for (uint32_t i = slot.first; i < index.end && rules_[i].token == token && !found; i++) found = matches(rules_[i]);
    return !found;
  });
  for (uint32_t i = index.begin; i < index.tokens_begin && !found; i++) found = matches(rules_[i]);
  return found;
}

bool FilterEngine::ShouldBlock(std::string_view url, std::string_view source_host, ResourceType type) const {
  size_t scheme = url.find("://");
  if (scheme == url.npos) return false;
  std::string lower = Lower(url);
  Request r;
  r.url = url;
  r.lower = lower;
  r.source_host = source_host;
  r.type = type;
  r.host_begin = scheme + 3;
  r.host_end = (std::min)(lower.find_first_of("/?#", r.host_begin), lower.size());
  if (size_t at = lower.find('@', r.host_begin); at < r.host_end) r.host_begin = at + 1;
  if (!AnyMatch(block_, r, false)) return false;
  return !AnyMatch(allow_, r, false) || AnyMatch(block_, r, true);
}

template <class F>
void FilterEngine::EachHiding(const std::vector<Hiding>& list, std::string_view host, F&& f) const {
  for (std::string_view d = host;;) {
    uint32_t hash = (uint32_t)HashDomain(d);
    auto it = std::lower_bound(list.begin(), list.end(), hash, [](const Hiding& h, uint32_t v) { return h.hash < v; });
    for (; it != list.end() && it->hash == hash; ++it) {
      if (Text(it->domain, it->domain_length) != d) continue;
      bool skip = false;
      if (it->excluded_length)
        EachPart(Text(it->excluded, it->excluded_length), ',', [&](std::string_view e) { skip |= HostMatches(host, e); });
      if (!skip) f(Text(it->selector, it->selector_length));
    }
    size_t dot = d.find('.');
    if (dot == d.npos) return;
    d.remove_prefix(dot + 1);
  }
}

std::vector<std::string> FilterEngine::HiddenSelectors(std::string_view host) const {
  std::vector<std::string> out;
  std::vector<std::string_view> shown;
  EachHiding(unhiding_, host, [&](std::string_view s) { shown.push_back(s); });
  EachHiding(hiding_, host, [&](std::string_view s) {
    if (std::find(shown.begin(), shown.end(), s) == shown.end()) out.emplace_back(s);
  });
  return out;
}

}  // namespace howl
