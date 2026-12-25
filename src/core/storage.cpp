#include "core/storage.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

#include "core/address.h"
#include "core/text.h"

namespace howl {

static const char kSchema[] = R"sql(
CREATE TABLE url(
  id INTEGER PRIMARY KEY, url TEXT NOT NULL UNIQUE, title TEXT NOT NULL DEFAULT '',
  visits INTEGER NOT NULL DEFAULT 0, typed INTEGER NOT NULL DEFAULT 0, last_visit INTEGER NOT NULL);
CREATE TABLE visit(
  id INTEGER PRIMARY KEY, url_id INTEGER NOT NULL REFERENCES url(id) ON DELETE CASCADE, time INTEGER NOT NULL);
CREATE INDEX visit_time ON visit(time);
CREATE INDEX visit_url ON visit(url_id);
CREATE TABLE bookmark(
  id INTEGER PRIMARY KEY, parent INTEGER REFERENCES bookmark(id) ON DELETE CASCADE,
  position INTEGER NOT NULL, folder INTEGER NOT NULL, title TEXT NOT NULL, url TEXT NOT NULL DEFAULT '');
CREATE INDEX bookmark_parent ON bookmark(parent, position);
CREATE INDEX bookmark_url ON bookmark(url);
INSERT INTO bookmark(id, parent, position, folder, title) VALUES
  (1, NULL, 0, 1, 'Bookmarks bar'), (2, NULL, 1, 1, 'Other bookmarks');
CREATE TABLE session_window(
  id INTEGER PRIMARY KEY, x INTEGER, y INTEGER, width INTEGER, height INTEGER, maximized INTEGER, active INTEGER);
CREATE TABLE session_tab(
  window_id INTEGER NOT NULL REFERENCES session_window(id) ON DELETE CASCADE, position INTEGER NOT NULL,
  url TEXT NOT NULL, title TEXT NOT NULL, pinned INTEGER NOT NULL, muted INTEGER NOT NULL);
CREATE TABLE permission(
  origin TEXT NOT NULL, kind TEXT NOT NULL, allowed INTEGER NOT NULL, PRIMARY KEY(origin, kind));
CREATE TABLE unblocked_site(domain TEXT PRIMARY KEY);
CREATE TABLE zoom(host TEXT PRIMARY KEY, factor REAL NOT NULL);
CREATE TABLE icon(host TEXT PRIMARY KEY, png BLOB NOT NULL);
CREATE TABLE download(
  id INTEGER PRIMARY KEY, url TEXT NOT NULL, path TEXT NOT NULL, total INTEGER NOT NULL,
  received INTEGER NOT NULL, state TEXT NOT NULL, started INTEGER NOT NULL);
CREATE TABLE meta(key TEXT PRIMARY KEY, value TEXT NOT NULL);
PRAGMA user_version = 1;
)sql";

Storage::Storage(const std::string& path) : db_(path) {
  db_.Exec("PRAGMA journal_mode = WAL; PRAGMA synchronous = NORMAL; PRAGMA foreign_keys = ON; PRAGMA secure_delete = ON;");
  int64_t version = 0;
  {
    auto q = db_.Query("PRAGMA user_version");
    if (q.Step()) version = q.Int(0);
  }
  if (version > 1) throw DatabaseError("The profile was written by a newer version of Howl.");
  if (version == 0) {
    Transaction t(db_);
    db_.Exec(kSchema);
    t.Commit();
  }
}

// ---- History

void Storage::AddVisit(const std::string& url, const std::string& title, bool typed, int64_t time) {
  Transaction t(db_);
  db_.Run(
      "INSERT INTO url(url, title, visits, typed, last_visit) VALUES(?1, ?2, 1, ?3, ?4) "
      "ON CONFLICT(url) DO UPDATE SET visits = visits + 1, typed = typed + ?3, last_visit = max(last_visit, ?4), "
      "title = CASE WHEN ?2 = '' THEN title ELSE ?2 END",
      url, title, typed, time);
  db_.Run("INSERT INTO visit(url_id, time) SELECT id, ?2 FROM url WHERE url = ?1", url, time);
  t.Commit();
}

void Storage::SetTitle(const std::string& url, const std::string& title) {
  db_.Run("UPDATE url SET title = ?2 WHERE url = ?1", url, title);
}

static std::string LikePattern(std::string_view term) {
  std::string out = "%";
  for (char c : term) {
    if (c == '%' || c == '_' || c == '\\') out += '\\';
    out += c;
  }
  return out + "%";
}

static std::vector<std::string> Terms(const std::string& text) {
  std::vector<std::string> out;
  for (auto t : Split(text, ' '))
    if (!Trim(t).empty() && out.size() < 8) out.emplace_back(Trim(t));
  return out;
}

// "AND (url LIKE ?n OR title LIKE ?n)" for each term; the caller binds them from `first`.
static std::string TermClause(size_t count, int first) {
  std::string out;
  for (size_t i = 0; i < count; i++) {
    std::string n = "?" + std::to_string(first + (int)i);
    out += " AND (url LIKE " + n + " ESCAPE '\\' OR title LIKE " + n + " ESCAPE '\\')";
  }
  return out;
}

static void BindTerms(Statement& q, const std::vector<std::string>& terms, int64_t a, int64_t b) {
  std::string p[8];
  for (size_t i = 0; i < terms.size(); i++) p[i] = LikePattern(terms[i]);
  switch (terms.size()) {
    case 0: q.Bind(a, b); break;
    case 1: q.Bind(a, b, p[0]); break;
    case 2: q.Bind(a, b, p[0], p[1]); break;
    case 3: q.Bind(a, b, p[0], p[1], p[2]); break;
    case 4: q.Bind(a, b, p[0], p[1], p[2], p[3]); break;
    case 5: q.Bind(a, b, p[0], p[1], p[2], p[3], p[4]); break;
    case 6: q.Bind(a, b, p[0], p[1], p[2], p[3], p[4], p[5]); break;
    case 7: q.Bind(a, b, p[0], p[1], p[2], p[3], p[4], p[5], p[6]); break;
    default: q.Bind(a, b, p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7]); break;
  }
}

std::vector<HistoryEntry> Storage::History(const std::string& search, int64_t before, int limit) {
  auto terms = Terms(search);
  auto q = db_.Query(
      "SELECT visit.id, url, title, time FROM visit JOIN url ON url.id = visit.url_id WHERE time < ?1" +
      TermClause(terms.size(), 3) + " ORDER BY time DESC, visit.id DESC LIMIT ?2");
  BindTerms(q, terms, before, limit);
  std::vector<HistoryEntry> out;
  while (q.Step()) out.push_back({q.Int(0), q.Text(1), q.Text(2), q.Int(3)});
  return out;
}

void Storage::DropOrphans() {
  db_.Exec(
      "DELETE FROM url WHERE NOT EXISTS(SELECT 1 FROM visit WHERE visit.url_id = url.id);"
      "UPDATE url SET visits = (SELECT count(*) FROM visit WHERE url_id = url.id),"
      " last_visit = (SELECT max(time) FROM visit WHERE url_id = url.id)"
      " WHERE visits <> (SELECT count(*) FROM visit WHERE url_id = url.id);");
  // An icon reveals that its site was visited, so it goes with the last trace of the host.
  std::vector<std::string> stale;
  auto q = db_.Query(
      "SELECT host FROM icon WHERE NOT EXISTS(SELECT 1 FROM url WHERE instr(url.url, '://' || icon.host) > 0) "
      "AND NOT EXISTS(SELECT 1 FROM bookmark WHERE instr(bookmark.url, '://' || icon.host) > 0)");
  while (q.Step()) stale.push_back(q.Text(0));
  for (auto& host : stale) db_.Run("DELETE FROM icon WHERE host = ?1", host);
}

void Storage::DeleteVisits(const std::vector<int64_t>& ids) {
  Transaction t(db_);
  for (int64_t id : ids) db_.Run("DELETE FROM visit WHERE id = ?1", id);
  DropOrphans();
  t.Commit();
}

void Storage::DeleteHistoryRange(int64_t from, int64_t to) {
  Transaction t(db_);
  db_.Run("DELETE FROM visit WHERE time >= ?1 AND time < ?2", from, to);
  DropOrphans();
  t.Commit();
}

std::vector<Suggestion> Storage::Suggest(const std::string& text, int limit, int64_t now) {
  auto terms = Terms(text);
  if (terms.empty()) return {};
  struct Scored {
    Suggestion s;
    double score;
  };
  std::vector<Scored> found;
  std::string typed = Lower(Trim(text));

  auto score = [&](const std::string& url, const std::string& title, double visits, double typed_count, double age_days) {
    double v = 2 * std::log2(1 + visits) + 3 * std::log2(1 + typed_count) + 4 / (1 + age_days / 7);
    std::string address = Lower(url);
    if (size_t at = address.find("://"); at != address.npos) address.erase(0, at + 3);
    if (address.starts_with("www.") && !typed.starts_with("www.")) address.erase(0, 4);
    if (address.starts_with(typed)) {
      v += 20;
      if (address.find('/') == address.size() - 1) v += 6;  // the site's front page
    }
    if (Lower(title).starts_with(typed)) v += 6;
    return v;
  };

  auto clause = TermClause(terms.size(), 3);
  {
    auto q = db_.Query("SELECT url, title, visits, typed, last_visit FROM url WHERE last_visit > ?1" + clause +
                       " ORDER BY typed DESC, visits DESC, last_visit DESC LIMIT ?2");
    BindTerms(q, terms, 0, 200);
    while (q.Step()) {
      double age = (std::max)(0.0, (now - q.Int(4)) / 86400000.0);
      found.push_back({{q.Text(0), q.Text(1)}, score(q.Text(0), q.Text(1), (double)q.Int(2), (double)q.Int(3), age)});
    }
  }
  {
    auto q = db_.Query("SELECT url, title FROM bookmark WHERE folder = ?1" + clause + " LIMIT ?2");
    BindTerms(q, terms, 0, 200);
    while (q.Step()) {
      auto it = std::find_if(found.begin(), found.end(), [&](auto& f) { return f.s.url == q.Text(0); });
      if (it != found.end()) {
        it->s.bookmark = true;
        it->score += 5;
      } else {
        found.push_back({{q.Text(0), q.Text(1), true}, 5 + score(q.Text(0), q.Text(1), 0, 0, 1e9)});
      }
    }
  }
  std::stable_sort(found.begin(), found.end(), [](auto& a, auto& b) { return a.score > b.score; });
  std::vector<Suggestion> out;
  for (auto& f : found) {
    if ((int)out.size() == limit) break;
    out.push_back(std::move(f.s));
  }
  return out;
}

// ---- Bookmarks

std::vector<Bookmark> Storage::Bookmarks() {
  auto q = db_.Query("SELECT id, coalesce(parent, 0), folder, title, url FROM bookmark ORDER BY parent, position");
  std::vector<Bookmark> out;
  while (q.Step()) out.push_back({q.Int(0), q.Int(1), q.Int(2) != 0, q.Text(3), q.Text(4)});
  return out;
}

std::vector<int64_t> Storage::Children(int64_t parent) {
  auto q = db_.Query("SELECT id FROM bookmark WHERE parent = ?1 ORDER BY position");
  q.Bind(parent);
  std::vector<int64_t> out;
  while (q.Step()) out.push_back(q.Int(0));
  return out;
}

void Storage::Renumber(const std::vector<int64_t>& ids) {
  for (size_t i = 0; i < ids.size(); i++) db_.Run("UPDATE bookmark SET position = ?2 WHERE id = ?1", ids[i], (int64_t)i);
}

int64_t Storage::AddBookmark(int64_t parent, bool folder, const std::string& title, const std::string& url, int index) {
  Transaction t(db_);
  auto siblings = Children(parent);
  db_.Run("INSERT INTO bookmark(parent, position, folder, title, url) VALUES(?1, ?2, ?3, ?4, ?5)", parent,
          (int64_t)siblings.size(), folder, title, folder ? std::string() : url);
  int64_t id = db_.LastId();
  if (index >= 0 && index < (int)siblings.size()) {
    siblings.insert(siblings.begin() + index, id);
    Renumber(siblings);
  }
  t.Commit();
  return id;
}

void Storage::EditBookmark(int64_t id, const std::string& title, const std::string& url) {
  db_.Run("UPDATE bookmark SET title = ?2, url = CASE folder WHEN 1 THEN '' ELSE ?3 END WHERE id = ?1 AND id > 2", id,
          title, url);
}

bool Storage::MoveBookmark(int64_t id, int64_t parent, int index) {
  if (id <= 2) return false;
  int64_t old_parent = 0;
  for (int64_t p = parent; p;) {
    if (p == id) return false;
    auto q = db_.Query("SELECT coalesce(parent, 0) FROM bookmark WHERE id = ?1 AND folder = 1");
    q.Bind(p);
    if (!q.Step()) return false;
    p = q.Int(0);
  }
  {
    auto q = db_.Query("SELECT parent FROM bookmark WHERE id = ?1");
    q.Bind(id);
    if (!q.Step()) return false;
    old_parent = q.Int(0);
  }
  Transaction t(db_);
  auto siblings = Children(parent);
  std::erase(siblings, id);
  index = index < 0 ? (int)siblings.size() : (std::min)(index, (int)siblings.size());
  siblings.insert(siblings.begin() + index, id);
  db_.Run("UPDATE bookmark SET parent = ?2 WHERE id = ?1", id, parent);
  Renumber(siblings);
  if (old_parent != parent) Renumber(Children(old_parent));
  t.Commit();
  return true;
}

void Storage::DeleteBookmark(int64_t id) {
  if (id > 2) db_.Run("DELETE FROM bookmark WHERE id = ?1", id);
}

std::optional<Bookmark> Storage::FindBookmark(const std::string& url) {
  auto q = db_.Query("SELECT id, parent, title FROM bookmark WHERE url = ?1 AND folder = 0 ORDER BY id LIMIT 1");
  q.Bind(url);
  if (!q.Step()) return std::nullopt;
  return Bookmark{q.Int(0), q.Int(1), false, q.Text(2), url};
}
int64_t Storage::AppendBookmark(int64_t parent, const ImportedBookmark& item) {
  db_.Run("INSERT INTO bookmark(parent, position, folder, title, url) "
          "SELECT ?1, coalesce(max(position), -1) + 1, ?2, ?3, ?4 FROM bookmark WHERE parent = ?1",
          parent, item.folder, item.title, item.url);
  return db_.LastId();
}
Storage::Imported Storage::ImportBookmarks(const ImportedBookmarks& from) {
  Imported out;
  std::set<std::string> known;
  std::map<std::pair<int64_t, std::string>, int64_t> folders;
  for (auto& b : Bookmarks()) {
    if (b.folder) folders.try_emplace({b.parent, b.title}, b.id);
    else known.insert(b.url);
  }
  auto has_news = [&](auto& self, const ImportedBookmark& item) -> bool {
    if (!item.folder) return !known.contains(item.url);
    return std::any_of(item.items.begin(), item.items.end(), [&](auto& i) { return self(self, i); });
  };
  // A folder without news is only counted, so one that was deleted here does not come back empty.
  auto add = [&](auto& self, const std::vector<ImportedBookmark>& items, int64_t parent) -> void {
    for (auto& item : items) {
      if (item.folder) {
        int64_t id = 0;
        if (has_news(has_news, item)) {
          auto [it, fresh] = folders.try_emplace({parent, item.title}, 0);
          if (fresh) it->second = AppendBookmark(parent, item);
          id = it->second;
        }
        self(self, item.items, id);
      } else if (known.contains(item.url)) {
        out.known++;
      } else {
        AppendBookmark(parent, item);
        out.added++;
      }
    }
  };
  Transaction t(db_);
  add(add, from.bar, kBookmarksBar);
  add(add, from.other, kOtherBookmarks);
  t.Commit();
  return out;
}

// ---- Session

void Storage::SaveSession(const Session& session) {
  Transaction t(db_);
  db_.Exec("DELETE FROM session_tab; DELETE FROM session_window;");
  for (auto& w : session) {
    db_.Run("INSERT INTO session_window(x, y, width, height, maximized, active) VALUES(?1, ?2, ?3, ?4, ?5, ?6)", w.x,
            w.y, w.width, w.height, w.maximized, w.active);
    int64_t id = db_.LastId();
    for (size_t i = 0; i < w.tabs.size(); i++) {
      auto& tab = w.tabs[i];
      db_.Run("INSERT INTO session_tab VALUES(?1, ?2, ?3, ?4, ?5, ?6)", id, (int64_t)i, tab.url, tab.title, tab.pinned,
              tab.muted);
    }
  }
  t.Commit();
}

Session Storage::LoadSession() {
  Session out;
  auto w = db_.Query("SELECT id, x, y, width, height, maximized, active FROM session_window ORDER BY id");
  while (w.Step()) {
    SessionWindow window{(int)w.Int(1), (int)w.Int(2), (int)w.Int(3), (int)w.Int(4), w.Int(5) != 0, (int)w.Int(6), {}};
    auto t = db_.Query("SELECT url, title, pinned, muted FROM session_tab WHERE window_id = ?1 ORDER BY position");
    t.Bind(w.Int(0));
    while (t.Step()) window.tabs.push_back({t.Text(0), t.Text(1), t.Int(2) != 0, t.Int(3) != 0});
    out.push_back(std::move(window));
  }
  return NormalizeSession(std::move(out));
}

// ---- Per-site choices

std::optional<bool> Storage::Permission(const std::string& origin, const std::string& kind) {
  auto q = db_.Query("SELECT allowed FROM permission WHERE origin = ?1 AND kind = ?2");
  q.Bind(origin, kind);
  if (!q.Step()) return std::nullopt;
  return q.Int(0) != 0;
}

void Storage::SetPermission(const std::string& origin, const std::string& kind, std::optional<bool> allowed) {
  if (allowed) db_.Run("INSERT OR REPLACE INTO permission VALUES(?1, ?2, ?3)", origin, kind, *allowed);
  else db_.Run("DELETE FROM permission WHERE origin = ?1 AND kind = ?2", origin, kind);
}

std::vector<SitePermission> Storage::Permissions() {
  auto q = db_.Query("SELECT origin, kind, allowed FROM permission ORDER BY origin, kind");
  std::vector<SitePermission> out;
  while (q.Step()) out.push_back({q.Text(0), q.Text(1), q.Int(2) != 0});
  return out;
}

bool Storage::BlockingDisabled(const std::string& domain) {
  auto q = db_.Query("SELECT 1 FROM unblocked_site WHERE domain = ?1");
  q.Bind(domain);
  return q.Step();
}

void Storage::SetBlockingDisabled(const std::string& domain, bool disabled) {
  if (disabled) db_.Run("INSERT OR IGNORE INTO unblocked_site VALUES(?1)", domain);
  else db_.Run("DELETE FROM unblocked_site WHERE domain = ?1", domain);
}

std::vector<std::string> Storage::BlockingDisabledSites() {
  auto q = db_.Query("SELECT domain FROM unblocked_site ORDER BY domain");
  std::vector<std::string> out;
  while (q.Step()) out.push_back(q.Text(0));
  return out;
}

double Storage::Zoom(const std::string& host) {
  auto q = db_.Query("SELECT factor FROM zoom WHERE host = ?1");
  q.Bind(host);
  return q.Step() ? q.Double(0) : 0;
}

void Storage::SetZoom(const std::string& host, double factor) {
  if (factor > 0) db_.Run("INSERT OR REPLACE INTO zoom VALUES(?1, ?2)", host, factor);
  else db_.Run("DELETE FROM zoom WHERE host = ?1", host);
}

void Storage::ClearSiteSettings() { db_.Exec("DELETE FROM permission; DELETE FROM unblocked_site; DELETE FROM zoom;"); }

// ---- Icons

void Storage::SetIcon(const std::string& host, std::string_view png) {
  db_.Run("INSERT OR REPLACE INTO icon VALUES(?1, ?2)", host, Statement::BlobView{png});
}

std::string Storage::Icon(const std::string& host) {
  auto q = db_.Query("SELECT png FROM icon WHERE host = ?1");
  q.Bind(host);
  return q.Step() ? q.Blob(0) : std::string();
}

// ---- Downloads

int64_t Storage::AddDownload(const DownloadRecord& r) {
  db_.Run("INSERT INTO download(url, path, total, received, state, started) VALUES(?1, ?2, ?3, ?4, ?5, ?6)", r.url,
          r.path, r.total, r.received, r.state, r.started);
  return db_.LastId();
}

void Storage::UpdateDownload(const DownloadRecord& r) {
  db_.Run("UPDATE download SET path = ?2, total = ?3, received = ?4, state = ?5 WHERE id = ?1", r.id, r.path, r.total,
          r.received, r.state);
}

std::vector<DownloadRecord> Storage::Downloads(int limit) {
  auto q = db_.Query("SELECT id, url, path, total, received, state, started FROM download ORDER BY id DESC LIMIT ?1");
  q.Bind(limit);
  std::vector<DownloadRecord> out;
  while (q.Step()) out.push_back({q.Int(0), q.Text(1), q.Text(2), q.Int(3), q.Int(4), q.Text(5), q.Int(6)});
  return out;
}

void Storage::DeleteDownload(int64_t id) { db_.Run("DELETE FROM download WHERE id = ?1", id); }
void Storage::DeleteDownloadRange(int64_t from, int64_t to) {
  db_.Run("DELETE FROM download WHERE started >= ?1 AND started < ?2", from, to);
}

void Storage::Checkpoint() { db_.Exec("PRAGMA wal_checkpoint(TRUNCATE);"); }

std::string Storage::Meta(const std::string& key) {
  auto q = db_.Query("SELECT value FROM meta WHERE key = ?1");
  q.Bind(key);
  return q.Step() ? q.Text(0) : std::string();
}

void Storage::SetMeta(const std::string& key, const std::string& value) {
  db_.Run("INSERT OR REPLACE INTO meta VALUES(?1, ?2)", key, value);
}

}  // namespace howl
