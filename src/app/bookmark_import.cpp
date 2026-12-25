// Finds and reads the bookmarks of other browsers.
#include "app/bookmark_import.h"

#include <shlobj.h>

#include <algorithm>
#include <fstream>

#include "app/common.h"

namespace howl {

namespace fs = std::filesystem;

static constexpr uintmax_t kMaxText = 64ull << 20, kMaxDatabase = 2ull << 30;

static fs::path DataFolder(bool roaming) {
#ifdef HOWL_TESTING
  wchar_t test[1024];
  DWORD length = GetEnvironmentVariableW(L"HOWL_TEST_BROWSERS", test, 1024);
  if (length && length < 1024) return fs::path(test) / (roaming ? L"Roaming" : L"Local");
#endif
  PWSTR path = nullptr;
  fs::path out;
  if (SUCCEEDED(SHGetKnownFolderPath(roaming ? FOLDERID_RoamingAppData : FOLDERID_LocalAppData, 0, nullptr, &path))) out = path;
  CoTaskMemFree(path);
  return out;
}

static std::string ReadText(const fs::path& path) {
  std::error_code e;
  uintmax_t size = fs::file_size(path, e);
  std::ifstream in(path, std::ios::binary);
  if (e || !in) throw std::runtime_error("The file could not be opened.");
  if (size > kMaxText) throw std::runtime_error("The file is too large.");
  std::string out((size_t)size, '\0');
  in.read(out.data(), (std::streamsize)out.size());
  if ((uintmax_t)in.gcount() != size) throw std::runtime_error("The file could not be read.");
  return out;
}

static std::vector<fs::path> Folders(const fs::path& parent) {
  std::vector<fs::path> out;
  std::error_code e;
  for (fs::directory_iterator it(parent, e), end; !e && it != end; it.increment(e))
    if (std::error_code ignored; it->is_directory(ignored)) out.push_back(it->path());
  std::sort(out.begin(), out.end());
  return out;
}
static bool IsFile(const fs::path& path) {
  std::error_code e;
  return fs::is_regular_file(path, e);
}

std::vector<BookmarkSource> FindBookmarkSources() {
  struct Browser {
    const char* name;
    bool roaming, firefox;
    const wchar_t* folder;
  };
  static constexpr Browser kBrowsers[] = {
      {"Chrome", false, false, L"Google\\Chrome\\User Data"},
      {"Edge", false, false, L"Microsoft\\Edge\\User Data"},
      {"Brave", false, false, L"BraveSoftware\\Brave-Browser\\User Data"},
      {"Firefox", true, true, L"Mozilla\\Firefox\\Profiles"},
      {"Firefox", false, true, L"Packages\\Mozilla.Firefox_n80bbvh6b1yt2\\LocalCache\\Roaming\\Mozilla\\Firefox\\Profiles"},  // Store
      {"Opera", true, false, L"Opera Software\\Opera Stable"},
      {"Opera GX", true, false, L"Opera Software\\Opera GX Stable"},
      {"Vivaldi", false, false, L"Vivaldi\\User Data"},
      {"Chromium", false, false, L"Chromium\\User Data"},
      {"LibreWolf", true, true, L"librewolf\\Profiles"},
      {"Zen", true, true, L"zen\\Profiles"},
      {"Waterfox", true, true, L"Waterfox\\Profiles"},
  };
  std::vector<BookmarkSource> out;
  const fs::path local = DataFolder(false), roaming = DataFolder(true);
  for (auto& browser : kBrowsers) {
    fs::path root = (browser.roaming ? roaming : local) / browser.folder;
    std::vector<fs::path> profiles = Folders(root);
    if (!browser.firefox) profiles.insert(profiles.begin(), root);  // Opera keeps its only profile right there
    json names;
    std::vector<BookmarkSource> found;
    for (auto& profile : profiles) {
      BookmarkSource source{"", browser.name, browser.firefox, {}};
      // Chrome keeps the bookmarks of the signed-in account in a file of their own.
      for (const wchar_t* file : {L"Bookmarks", L"AccountBookmarks"})
        if (!browser.firefox && IsFile(profile / file)) source.files.push_back(profile / file);
      if (browser.firefox && IsFile(profile / L"places.sqlite")) source.files.push_back(profile / L"places.sqlite");
      if (source.files.empty()) continue;
      source.id = Narrow(profile.wstring());
      found.push_back(std::move(source));
    }
    if (found.size() > 1) {
      if (!browser.firefox) {
        Guard([&] {
          json state = json::parse(ReadText(root / L"Local State"), nullptr, false);
          names = state.at("profile").at("info_cache");
        });
      }
      for (auto& source : found) {
        std::string folder = Narrow(source.files[0].parent_path().filename().wstring()), label = folder;
        if (browser.firefox && label.find('.') != std::string::npos) label = label.substr(label.find('.') + 1);  // "x1y2.default-release"
        if (names.is_object() && names.contains(folder) && names[folder].is_object()) {
          auto& name = names[folder]["name"];
          if (name.is_string() && !name.get<std::string>().empty()) label = name;
        }
        source.name += ", " + label;
      }
    }
    std::move(found.begin(), found.end(), std::back_inserter(out));
  }
  return out;
}

// Firefox locks its database while it runs, so a copy is read. The newest changes may still be in
// the log next to it.
static ImportedBookmarks ReadFirefoxCopy(const fs::path& places, const fs::path& scratch) {
  struct Folder {
    fs::path path;
    ~Folder() {
      std::error_code e;
      fs::remove_all(path, e);  // the copy also holds the other browser's history
    }
  } folder{scratch};
  std::error_code e;
  if (uintmax_t size = fs::file_size(places, e); e || size > kMaxDatabase) throw std::runtime_error("The bookmarks could not be read.");
  fs::create_directories(scratch, e);
  fs::path copy = scratch / L"places.sqlite", log = places;
  log += L"-wal";
  if (!CopyFileW(places.c_str(), copy.c_str(), TRUE)) throw std::runtime_error("The bookmarks could not be copied.");
  if (IsFile(log)) CopyFileW(log.c_str(), (copy.wstring() + L"-wal").c_str(), TRUE);
  return ReadFirefoxBookmarks(Narrow(copy.wstring()));
}

ImportedBookmarks ReadBookmarkSource(const BookmarkSource& source, const fs::path& scratch) {
  if (source.firefox) return ReadFirefoxCopy(source.files.at(0), scratch);
  ImportedBookmarks all;
  for (auto& file : source.files) Append(all, ParseChromiumBookmarks(ReadText(file)));
  return all;
}
ImportedBookmarks ReadBookmarkHtml(const fs::path& file) { return ParseBookmarkHtml(ReadText(file)); }

}  // namespace howl
