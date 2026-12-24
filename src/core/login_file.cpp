#include "core/login_file.h"

#include <algorithm>
#include <map>
#include <stdexcept>

#include "core/address.h"
#include "core/passwords.h"
#include "core/text.h"

namespace howl {

namespace {

constexpr size_t kMaxFile = 32u << 20, kMaxRows = 50000;

// A field as it stands in the file. Quoted fields are unescaped only when copied out, so that a
// password never passes through ordinary memory.
struct Field {
  std::string_view raw;
  bool quoted = false;

  size_t CopyTo(char* out) const {
    size_t n = 0;
    for (size_t i = 0; i < raw.size(); i++) {
      out[n++] = raw[i];
      if (quoted && raw[i] == '"') i++;  // "" stands for "
    }
    return n;
  }
  std::string Text() const {
    std::string out(raw.size(), '\0');
    out.resize(CopyTo(out.data()));
    return out;
  }
  SecureBytes Secret() const {
    if (raw.empty()) return {};
    SecureBytes out(raw.size());
    out.Shrink(CopyTo(reinterpret_cast<char*>(out.data())));
    return out;
  }
};

class Reader {
 public:
  explicit Reader(std::string_view text) : text_(text) {
    if (text_.starts_with("\xEF\xBB\xBF")) text_.remove_prefix(3);
  }
  bool Row(std::vector<Field>& out) {
    out.clear();
    while (at_ < text_.size() && (text_[at_] == '\r' || text_[at_] == '\n')) at_++;
    if (at_ >= text_.size()) return false;
    for (;;) {
      Field f;
      if (at_ < text_.size() && text_[at_] == '"') {
        f.quoted = true;
        size_t start = ++at_;
        for (;; at_++) {
          if (at_ >= text_.size()) throw std::invalid_argument("The file ends in the middle of a quoted field.");
          if (text_[at_] != '"') continue;
          if (at_ + 1 < text_.size() && text_[at_ + 1] == '"') at_++;
          else break;
        }
        f.raw = text_.substr(start, at_ - start);
        at_++;
      } else {
        size_t end = text_.find_first_of(",\r\n", at_);
        if (end == text_.npos) end = text_.size();
        f.raw = text_.substr(at_, end - at_);
        at_ = end;
      }
      out.push_back(f);
      if (at_ >= text_.size() || text_[at_] != ',') return true;
      at_++;
    }
  }

 private:
  std::string_view text_;
  size_t at_ = 0;
};

int64_t Number(const std::string& s) {
  int64_t v = 0;
  for (char c : s) {
    if (!IsDigit(c) || v > INT64_MAX / 100) return 0;
    v = v * 10 + c - '0';
  }
  return v;
}

}  // namespace

std::vector<ImportRow> ParseLoginCsv(const SecureBytes& file, const PublicSuffixes& suffixes) {
  if (file.size() > kMaxFile) throw std::invalid_argument("The file is too large.");
  Reader reader(file.view());
  std::vector<Field> fields;
  std::map<std::string, size_t> columns;
  if (reader.Row(fields))
    for (size_t i = 0; i < fields.size(); i++) columns.emplace(Lower(Trim(fields[i].Text())), i);
  if (!columns.contains("url") || !columns.contains("username") || !columns.contains("password"))
    throw std::invalid_argument("The file has no url, username and password columns.");

  std::vector<ImportRow> rows;
  while (reader.Row(fields)) {
    if (rows.size() == kMaxRows) throw std::invalid_argument("The file has too many rows.");
    auto field = [&](const char* name) {
      auto it = columns.find(name);
      return it == columns.end() || it->second >= fields.size() ? Field{} : fields[it->second];
    };
    ImportRow row;
    LoginChange& c = row.change;
    c.fields.url = Trim(field("url").Text());
    c.fields.username = field("username").Text();
    c.fields.title = field("title").Text();                               // Howl
    if (c.fields.title.empty()) c.fields.title = field("name").Text();    // Chrome and Edge
    c.fields.siblings = field("subdomains").raw == "1";
    c.password = field("password").Secret();
    c.notes = field("notes").raw.empty() ? field("note").Secret() : field("notes").Secret();
    c.created = Number(field("timecreated").Text());  // Firefox and Howl
    c.used = Number(field("timelastused").Text());
    c.modified = Number(field("timepasswordchanged").Text());
    std::string origin = LoginOrigin(c.fields.url, suffixes);
    if (origin.empty() || c.password->empty()) {
      row.kind = ImportRow::Kind::Invalid;
    } else {
      if (HostOf(c.fields.url) != HostOf(origin)) c.fields.url = origin;  // no scheme, or a Unicode host
      if (c.fields.title.empty()) c.fields.title = HostOf(origin);
    }
    rows.push_back(std::move(row));
  }
  return rows;
}

void JudgeImport(std::vector<ImportRow>& rows, Vault& vault) {
  std::multimap<std::pair<std::string, std::string>, std::string> known;
  for (auto& l : vault.logins()) known.emplace(std::pair(l.origin, l.username), l.id);
  std::map<std::pair<std::string, std::string>, const ImportRow*> earlier;  // rows of the same file
  for (auto& row : rows) {
    if (row.kind == ImportRow::Kind::Invalid) continue;
    std::pair key(OriginOf(row.change.fields.url), row.change.fields.username);
    row.kind = ImportRow::Kind::New;
    row.existing.clear();
    auto [begin, end] = known.equal_range(key);
    for (auto it = begin; it != end; ++it) {
      if (vault.Password(it->second).Equals(*row.change.password)) {
        row.kind = ImportRow::Kind::Duplicate;
        break;
      }
      row.kind = ImportRow::Kind::Conflict;
      row.existing = it->second;
    }
    auto [seen, first] = earlier.emplace(key, &row);
    if (!first && row.kind == ImportRow::Kind::New && seen->second->change.password->Equals(*row.change.password))
      row.kind = ImportRow::Kind::Duplicate;
  }
}

SecureBytes WriteLoginCsv(Vault& vault) {
  static constexpr std::string_view kHeader =
      "title,url,username,password,notes,subdomains,timeCreated,timeLastUsed,timePasswordChanged\r\n";
  struct Row {
    const Login* login;
    SecureBytes password, notes;
  };
  std::vector<Row> rows;
  size_t size = kHeader.size();
  for (auto& l : vault.logins()) {
    rows.push_back({&l, vault.Password(l.id), vault.Notes(l.id)});
    size += 2 * (l.title.size() + l.url.size() + l.username.size() + rows.back().password.size() + rows.back().notes.size()) + 120;
  }
  SecureBytes out(size);
  size_t n = 0;
  auto raw = [&](std::string_view s) {
    memcpy(out.data() + n, s.data(), s.size());
    n += s.size();
  };
  auto quoted = [&](std::string_view s) {
    out.data()[n++] = '"';
    for (char c : s) {
      if (c == '"') out.data()[n++] = '"';
      out.data()[n++] = (unsigned char)c;
    }
    raw("\",");
  };
  raw(kHeader);
  for (auto& r : rows) {
    quoted(r.login->title);
    quoted(r.login->url);
    quoted(r.login->username);
    quoted(r.password.view());
    quoted(r.notes.view());
    raw(r.login->siblings ? "1," : "0,");
    raw(std::to_string(r.login->created) + "," + std::to_string(r.login->used) + "," + std::to_string(r.login->modified) + "\r\n");
  }
  out.Shrink(n);
  return out;
}

}  // namespace howl
