#pragma once
#include <string>
#include <string_view>
#include <vector>

namespace howl {

struct ImportedBookmark {
  bool folder = false;
  std::string title, url;
  std::vector<ImportedBookmark> items;
};
struct ImportedBookmarks {
  std::vector<ImportedBookmark> bar, other;
  int unusable = 0;  // scripts, settings pages of the other browser, broken addresses
};

// Bookmarks of other browsers. Only web addresses and local files are taken over, and folders
// that hold none are left out. All three throw on a file that is something else.
ImportedBookmarks ParseChromiumBookmarks(std::string_view file);        // "Bookmarks", JSON
ImportedBookmarks ParseBookmarkHtml(std::string_view file);             // what every browser exports
ImportedBookmarks ReadFirefoxBookmarks(const std::string& utf8_path);   // a copy of places.sqlite

// Adds the bookmarks of `from`, for a browser that keeps them in two files.
void Append(ImportedBookmarks& to, ImportedBookmarks from);

}  // namespace howl
