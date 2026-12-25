#pragma once
#include <optional>
#include <string>
#include <vector>

#include "core/bookmark_file.h"
#include "core/database.h"
#include "core/session.h"

namespace howl {

struct HistoryEntry {
  int64_t visit_id = 0;
  std::string url, title;
  int64_t time = 0;  // Unix ms
};
struct Bookmark {
  int64_t id = 0, parent = 0;
  bool folder = false;
  std::string title, url;
};
struct Suggestion {
  std::string url, title;
  bool bookmark = false;
};
struct DownloadRecord {
  int64_t id = 0;
  std::string url, path;
  int64_t total = 0, received = 0;
  std::string state;  // "complete", "cancelled" or "failed"
  int64_t started = 0;
};
struct SitePermission {
  std::string origin, kind;
  bool allowed = false;
};

inline constexpr int64_t kBookmarksBar = 1;
inline constexpr int64_t kOtherBookmarks = 2;

class Storage {
 public:
  explicit Storage(const std::string& utf8_path);

  // History
  void AddVisit(const std::string& url, const std::string& title, bool typed, int64_t time);
  void SetTitle(const std::string& url, const std::string& title);
  std::vector<HistoryEntry> History(const std::string& search, int64_t before, int limit);
  void DeleteVisits(const std::vector<int64_t>& ids);
  void DeleteHistoryRange(int64_t from, int64_t to);  // [from, to)
  std::vector<Suggestion> Suggest(const std::string& text, int limit, int64_t now);

  // Bookmarks. The two root folders always exist and cannot be changed.
  std::vector<Bookmark> Bookmarks();  // siblings in order
  int64_t AddBookmark(int64_t parent, bool folder, const std::string& title, const std::string& url, int index = -1);
  void EditBookmark(int64_t id, const std::string& title, const std::string& url);
  bool MoveBookmark(int64_t id, int64_t parent, int index);  // false if it would create a cycle
  void DeleteBookmark(int64_t id);                           // folders take their contents along
  std::optional<Bookmark> FindBookmark(const std::string& url);
  struct Imported {
    int added = 0, known = 0;
  };
  // Folders of the same name are filled up; addresses that are bookmarked already are left alone.
  Imported ImportBookmarks(const ImportedBookmarks& from);

  // Session
  void SaveSession(const Session& session);
  Session LoadSession();

  // Per-site choices
  std::optional<bool> Permission(const std::string& origin, const std::string& kind);
  void SetPermission(const std::string& origin, const std::string& kind, std::optional<bool> allowed);
  std::vector<SitePermission> Permissions();
  bool BlockingDisabled(const std::string& domain);
  void SetBlockingDisabled(const std::string& domain, bool disabled);
  std::vector<std::string> BlockingDisabledSites();
  double Zoom(const std::string& host);  // 0 when not set
  void SetZoom(const std::string& host, double factor);
  void ClearSiteSettings();

  // Icons, by host
  void SetIcon(const std::string& host, std::string_view png);
  std::string Icon(const std::string& host);

  // Downloads
  int64_t AddDownload(const DownloadRecord& record);
  void UpdateDownload(const DownloadRecord& record);
  std::vector<DownloadRecord> Downloads(int limit);
  void DeleteDownload(int64_t id);
  void DeleteDownloadRange(int64_t from, int64_t to);

  void Checkpoint();  // folds the write-ahead log into the database so deleted rows leave the disk
  std::string Meta(const std::string& key);
  void SetMeta(const std::string& key, const std::string& value);

 private:
  void DropOrphans();
  std::vector<int64_t> Children(int64_t parent);
  int64_t AppendBookmark(int64_t parent, const ImportedBookmark& item);
  void Renumber(const std::vector<int64_t>& ids);
  Database db_;
};

}  // namespace howl
