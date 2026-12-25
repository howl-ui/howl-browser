#pragma once
#include <filesystem>
#include <string>
#include <vector>

#include "core/bookmark_file.h"

namespace howl {

// A profile of another browser that keeps bookmarks on this computer.
struct BookmarkSource {
  std::string id;    // stays the same between two looks
  std::string name;  // "Chrome", or "Chrome, Work" if several profiles have bookmarks
  bool firefox = false;
  std::vector<std::filesystem::path> files;
};

// Looks at which files exist, and at the names of the profiles if a browser has several. No
// bookmarks are read before the user picks a browser.
std::vector<BookmarkSource> FindBookmarkSources();
// Never writes to the other browser's files. `scratch` must not exist, and is gone afterwards.
ImportedBookmarks ReadBookmarkSource(const BookmarkSource& source, const std::filesystem::path& scratch);
ImportedBookmarks ReadBookmarkHtml(const std::filesystem::path& file);

}  // namespace howl
