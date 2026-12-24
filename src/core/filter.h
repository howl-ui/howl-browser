#pragma once
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <regex>
#include <string>
#include <string_view>
#include <vector>

#include "core/suffix.h"

namespace howl {

enum ResourceType : uint32_t {
  kOther = 1 << 0,
  kScript = 1 << 1,
  kImage = 1 << 2,
  kStylesheet = 1 << 3,
  kXhr = 1 << 4,
  kSubdocument = 1 << 5,
  kFont = 1 << 6,
  kMedia = 1 << 7,
  kWebsocket = 1 << 8,
  kPing = 1 << 9,
  kObject = 1 << 10,
  kDocument = 1 << 11,  // top-level navigation; only rules that name it apply
  kPopup = 1 << 12,     // likewise
};

// Adblock Plus syntax: network rules plus site-specific element hiding ("example.com##.ad").
// Generic element hiding is not applied. Immutable after loading, so it can be built off-thread.
//
// This runs for every request of every page, on over 100,000 rules. So rules are small and lie next
// to each other by token, their texts share one buffer, and a check allocates one string.
class FilterEngine {
 public:
  FilterEngine(std::shared_ptr<const PublicSuffixes> suffixes, std::initializer_list<std::string_view> lists);

  // `source_host` is the host of the document that made the request.
  bool ShouldBlock(std::string_view url, std::string_view source_host, ResourceType type) const;
  // Selectors to hide on `host`, ready for a style sheet.
  std::vector<std::string> HiddenSelectors(std::string_view host) const;
  size_t rule_count() const { return rules_.size(); }

 private:
  enum Flags : uint8_t {
    kHostAnchor = 1, kStartAnchor = 2, kEndAnchor = 4, kMatchCase = 8,
    kException = 16, kImportant = 32, kThirdParty = 64, kFirstParty = 128,
  };
  struct Rule {
    uint32_t token = 0;    // hash of a word that every matching URL contains, or 0
    uint32_t pattern = 0;  // where it starts in text_; lowercase unless kMatchCase; '*' and '^' keep their meaning
    uint32_t limits = 0;   // index in limits_, 0 for none
    uint16_t length = 0;
    uint16_t types = 0;
    uint16_t regex = 0;  // index in regexes_, 0 for none
    uint8_t flags = 0;
  };
  struct Limits {  // the domain= option
    uint32_t first = 0, count = 0;  // in domains_, sorted by hash
    bool only = false;              // names sites where the rule applies, not just exceptions
  };
  struct Regex {
    std::regex regex;
    std::string literal;  // lowercase text without which the expression cannot match
  };
  struct Hiding {
    uint32_t hash;                        // of the domain
    uint32_t domain, selector, excluded;  // in text_
    uint16_t domain_length, selector_length, excluded_length;  // excluded: "a.com,b.com"
  };
  struct Request;

  // Rules grouped by their token, with a hash table on top.
  struct Index {
    struct Slot {
      uint32_t token = 0, first = 0;
    };
    uint32_t begin = 0, end = 0;  // the rules of this index; those without a token come first
    uint32_t tokens_begin = 0;
    std::vector<Slot> slots;  // the size is a power of two
    // The slot of this token, or the empty one where it would go.
    template <class Self>
    static auto& FindIn(Self& self, uint32_t token) {
      size_t mask = self.slots.size() - 1;
      size_t i = token & mask;
      while (self.slots[i].token && self.slots[i].token != token) i = (i + 1) & mask;
      return self.slots[i];
    }
    Slot& Find(uint32_t token) { return FindIn(*this, token); }
    const Slot& Find(uint32_t token) const { return FindIn(*this, token); }
  };

  void AddList(std::string_view text);
  void AddRule(std::string_view line);
  void AddHiding(std::string_view domains, std::string_view selector, bool exception);
  void Build();
  uint32_t Keep(std::string_view text);
  std::string_view Text(uint32_t at, size_t length) const { return std::string_view(text_).substr(at, length); }
  bool Matches(const Rule& rule, Request& request) const;
  bool InDomains(const Limits& limits, Request& request) const;
  bool AnyMatch(const Index& index, Request& request, bool important) const;
  uint32_t BestToken(const Rule& rule, const std::vector<uint32_t>& frequency) const;
  template <class F>
  void EachHiding(const std::vector<Hiding>& list, std::string_view host, F&& f) const;

  std::shared_ptr<const PublicSuffixes> suffixes_;
  std::string text_;
  std::vector<Rule> rules_;
  std::vector<Limits> limits_;
  std::vector<uint64_t> domains_;  // hashes; the lowest bit is set for "~domain"
  std::vector<Regex> regexes_;
  Index block_, allow_;
  std::vector<Hiding> hiding_, unhiding_;  // in order of their hash
};

}  // namespace howl
