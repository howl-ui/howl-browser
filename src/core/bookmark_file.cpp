#include "core/bookmark_file.h"

#include <algorithm>
#include <iterator>
#include <map>
#include <nlohmann/json.hpp>
#include <stdexcept>

#include "core/address.h"
#include "core/database.h"
#include "core/text.h"

namespace howl {

using nlohmann::json;
using Items = std::vector<ImportedBookmark>;

// Deeper folders are no one's bookmarks, and must not cost the stack.
static constexpr int kMaxDepth = 64;
static constexpr size_t kMaxUrl = 32 * 1024;
static constexpr const char* kMobile = "Mobile bookmarks";

static std::string CleanTitle(std::string_view text) {
  std::string out;
  for (char c : Narrow(Widen(text))) {  // the round trip replaces what is not UTF-8
    if ((unsigned char)c < 0x20 || c == 0x7f) c = ' ';
    if (c != ' ' || (!out.empty() && out.back() != ' ')) out += c;
  }
  return std::string(Trim(out));
}

// "" for an address that is not taken over.
static std::string CleanUrl(std::string_view text) {
  std::string url = Narrow(Widen(Trim(text)));
  std::erase_if(url, [](char c) { return (unsigned char)c < 0x20 || c == 0x7f; });
  if (url.size() > kMaxUrl) return {};
  std::string scheme = Lower(url.substr(0, url.find(':')));
  if (scheme == "file") return url;
  return (scheme == "http" || scheme == "https") && !HostOf(url).empty() ? url : std::string();
}

static void AddBookmark(ImportedBookmarks& all, Items& to, std::string_view title, std::string_view url) {
  std::string clean = CleanUrl(url);
  if (clean.empty()) all.unusable++;
  else to.push_back({false, CleanTitle(title), std::move(clean), {}});
}

static void DropEmptyFolders(Items& items) {
  for (auto& item : items) DropEmptyFolders(item.items);
  std::erase_if(items, [](auto& item) { return item.folder && item.items.empty(); });
}
static ImportedBookmarks Finish(ImportedBookmarks all) {
  DropEmptyFolders(all.bar);
  DropEmptyFolders(all.other);
  return all;
}

void Append(ImportedBookmarks& to, ImportedBookmarks from) {
  std::move(from.bar.begin(), from.bar.end(), std::back_inserter(to.bar));
  std::move(from.other.begin(), from.other.end(), std::back_inserter(to.other));
  to.unusable += from.unusable;
}

// ---- Chrome, Edge, Brave and their relatives

static std::string TextOf(const json& node, const char* key) {
  auto it = node.find(key);
  return it != node.end() && it->is_string() ? it->get<std::string>() : std::string();
}
static void AddChromium(ImportedBookmarks& all, Items& to, const json& folder, int depth) {
  auto children = folder.find("children");
  if (children == folder.end() || !children->is_array() || depth > kMaxDepth) return;
  for (auto& child : *children) {
    if (!child.is_object()) continue;
    std::string type = TextOf(child, "type");
    if (type == "url") {
      AddBookmark(all, to, TextOf(child, "name"), TextOf(child, "url"));
    } else if (type == "folder") {
      ImportedBookmark made{true, CleanTitle(TextOf(child, "name")), {}, {}};
      AddChromium(all, made.items, child, depth + 1);
      to.push_back(std::move(made));
    }
  }
}
ImportedBookmarks ParseChromiumBookmarks(std::string_view file) {
  json j = json::parse(file, nullptr, false);
  if (!j.is_object() || !j.contains("roots") || !j["roots"].is_object()) throw std::invalid_argument("The bookmarks could not be read.");
  const json& roots = j["roots"];
  ImportedBookmarks all;
  auto root = [&](const char* name, Items& to) {
    if (auto it = roots.find(name); it != roots.end() && it->is_object()) AddChromium(all, to, *it, 0);
  };
  ImportedBookmark mobile{true, kMobile, {}, {}};
  root("bookmark_bar", all.bar);
  root("other", all.other);
  root("synced", mobile.items);
  all.other.push_back(std::move(mobile));
  return Finish(std::move(all));
}

// ---- Firefox and its relatives

ImportedBookmarks ReadFirefoxBookmarks(const std::string& path) {
  struct Row {
    int64_t id = 0;
    bool folder = false;
    std::string title, url;
  };
  std::map<int64_t, std::vector<Row>> children;
  std::map<std::string, int64_t> roots;
  {
    Database db(path);
    auto q = db.Query(
        "SELECT b.id, coalesce(b.parent, 0), b.type, coalesce(b.title, ''), coalesce(p.url, ''), coalesce(b.guid, '') "
        "FROM moz_bookmarks b LEFT JOIN moz_places p ON p.id = b.fk ORDER BY b.parent, b.position");
    while (q.Step()) {
      int64_t type = q.Int(2);
      std::string guid = q.Text(5);
      if (guid.size() == 12 && guid.ends_with("____")) roots[guid] = q.Int(0);
      if (type == 1 || type == 2) children[q.Int(1)].push_back({q.Int(0), type == 2, q.Text(3), q.Text(4)});
    }
  }
  ImportedBookmarks all;
  auto add = [&](auto& self, Items& to, int64_t folder, int depth) -> void {
    auto it = children.find(folder);
    if (it == children.end() || depth > kMaxDepth) return;
    for (auto& row : it->second) {
      if (row.folder) {
        ImportedBookmark made{true, CleanTitle(row.title), {}, {}};
        self(self, made.items, row.id, depth + 1);
        to.push_back(std::move(made));
      } else if (!row.url.starts_with("place:")) {  // Firefox's own searches, such as "Most visited"
        AddBookmark(all, to, row.title, row.url);
      }
    }
  };
  auto root = [&](const char* guid, Items& to) {
    if (auto it = roots.find(guid); it != roots.end()) add(add, to, it->second, 0);
  };
  ImportedBookmark mobile{true, kMobile, {}, {}};
  root("toolbar_____", all.bar);
  root("menu________", all.other);
  root("unfiled_____", all.other);
  root("mobile______", mobile.items);
  all.other.push_back(std::move(mobile));
  return Finish(std::move(all));
}

// ---- The HTML file every browser can export

static std::string DecodeEntities(std::string_view s) {
  static const std::map<std::string_view, std::string_view> kNamed = {
      {"amp", "&"}, {"lt", "<"}, {"gt", ">"}, {"quot", "\""}, {"apos", "'"}, {"nbsp", " "}};
  std::string out;
  for (size_t i = 0; i < s.size(); i++) {
    size_t end = s[i] == '&' ? s.substr(i, 12).find(';') : std::string_view::npos;
    if (end == std::string_view::npos) {
      out += s[i];
      continue;
    }
    std::string_view name = s.substr(i + 1, end - 1);
    if (auto it = kNamed.find(name); it != kNamed.end()) {
      out += it->second;
    } else if (name.size() > 1 && name[0] == '#') {
      bool hex = name[1] == 'x' || name[1] == 'X';
      std::string digits(name.substr(hex ? 2 : 1));
      char* stop = nullptr;
      unsigned long code = digits.empty() || !isxdigit((unsigned char)digits[0]) ? 0 : strtoul(digits.c_str(), &stop, hex ? 16 : 10);
      if (!code || *stop || code > 0x10FFFF || (code >= 0xD800 && code < 0xE000)) {
        out += s[i];
        continue;
      }
      std::wstring wide;
      if (code > 0xFFFF) wide = {(wchar_t)(0xD7C0 + (code >> 10)), (wchar_t)(0xDC00 + (code & 0x3FF))};
      else wide = (wchar_t)code;
      out += Narrow(wide);
    } else {
      out += s[i];
      continue;
    }
    i += end;
  }
  return out;
}

static bool IsSpace(char c) { return c == ' ' || (c >= '\t' && c <= '\r'); }

// The position of the '>' that ends the tag at `at`. One inside quotes does not.
static size_t TagEnd(std::string_view s, size_t at) {
  char quote = 0;
  for (; at < s.size(); at++) {
    if (quote) {
      if (s[at] == quote) quote = 0;
    } else if (s[at] == '"' || s[at] == '\'') {
      quote = s[at];
    } else if (s[at] == '>') {
      return at;
    }
  }
  return std::string_view::npos;
}

// An attribute of a tag, given without its angle brackets.
static std::string Attribute(std::string_view tag, std::string_view name) {
  size_t i = 0;
  auto skip = [&] {
    while (i < tag.size() && IsSpace(tag[i])) i++;
  };
  while (i < tag.size() && !IsSpace(tag[i])) i++;  // the tag's name
  for (;;) {
    skip();
    if (i >= tag.size()) return {};
    size_t start = i++;
    while (i < tag.size() && !IsSpace(tag[i]) && tag[i] != '=') i++;
    std::string key = Lower(tag.substr(start, i - start));
    skip();
    std::string_view value;
    if (i < tag.size() && tag[i] == '=') {
      i++;
      skip();
      if (i < tag.size() && (tag[i] == '"' || tag[i] == '\'')) {
        size_t end = (std::min)(tag.find(tag[i], i + 1), tag.size());
        value = tag.substr(i + 1, end - i - 1);
        i = (std::min)(end + 1, tag.size());
      } else {
        start = i;
        while (i < tag.size() && !IsSpace(tag[i])) i++;
        value = tag.substr(start, i - start);
      }
    }
    if (key == name) return DecodeEntities(value);
  }
}

ImportedBookmarks ParseBookmarkHtml(std::string_view s) {
  const std::string lower = Lower(s);  // ASCII only, so positions stay the same
  if (std::string_view(lower).substr(0, 4096).find("netscape-bookmark-file") == std::string_view::npos)
    throw std::invalid_argument("This is not a bookmarks file. Export the bookmarks in the other browser, and choose the HTML file it saves.");
  ImportedBookmarks all;
  // Folders that are open, innermost last. A folder's list only grows while it is the innermost,
  // so the pointers to those inside it stay good.
  std::vector<Items*> open = {&all.other};
  Items* next = nullptr;  // the folder whose heading was just read
  for (size_t i = 0; (i = lower.find('<', i)) != std::string::npos;) {
    if (lower.compare(i, 4, "<!--") == 0) {
      if ((i = lower.find("-->", i)) == std::string::npos) break;
      continue;
    }
    size_t end = TagEnd(lower, i);
    if (end == std::string::npos) break;
    std::string_view tag = s.substr(i + 1, end - i - 1);
    size_t length = 0;
    while (length < tag.size() && !IsSpace(tag[length])) length++;
    std::string name = Lower(tag.substr(0, length));
    i = end + 1;
    if (name == "dl") {
      open.push_back(next && open.size() <= kMaxDepth ? next : open.back());
      next = nullptr;
    } else if (name == "/dl") {
      if (open.size() > 1) open.pop_back();
      next = nullptr;
    } else if (name == "h3" || name == "a") {
      size_t close = lower.find("</" + name, i);
      if (close == std::string::npos) break;
      std::string title = DecodeEntities(s.substr(i, close - i));
      i = close;
      Items& items = *open.back();
      next = nullptr;
      if (name == "a") {
        std::string url = Attribute(tag, "href");
        if (!url.starts_with("place:")) AddBookmark(all, items, title, url);
      } else if (Lower(Attribute(tag, "personal_toolbar_folder")) == "true") {
        next = &all.bar;
      } else if (Lower(Attribute(tag, "unfiled_bookmarks_folder")) == "true") {
        next = &all.other;
      } else {
        items.push_back({true, CleanTitle(title), {}, {}});
        next = &items.back().items;
      }
    }
  }
  return Finish(std::move(all));
}

}  // namespace howl
