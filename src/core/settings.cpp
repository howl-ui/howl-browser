#include "core/settings.h"

#include <windows.h>

#include <fstream>

#include "core/text.h"

namespace howl {

using nlohmann::json;

const std::vector<SearchEngine>& Settings::Engines() {
  static const std::vector<SearchEngine> engines = {
      {"duckduckgo", "DuckDuckGo", "https://duckduckgo.com/?q=%s"},
      {"brave", "Brave Search", "https://search.brave.com/search?q=%s"},
      {"startpage", "Startpage", "https://www.startpage.com/sp/search?query=%s"},
      {"google", "Google", "https://www.google.com/search?q=%s"},
      {"bing", "Bing", "https://www.bing.com/search?q=%s"},
      {"ecosia", "Ecosia", "https://www.ecosia.org/search?q=%s"},
      {"kagi", "Kagi", "https://kagi.com/search?q=%s"},
  };
  return engines;
}

static bool ValidSearchUrl(const std::string& url) {
  return (url.starts_with("https://") || url.starts_with("http://")) && url.find("%s") != url.npos;
}

const SearchEngine& Settings::Engine() const {
  if (search_engine == "custom" && ValidSearchUrl(custom_search_url)) {
    size_t begin = custom_search_url.find("://") + 3;
    custom_ = {"custom", custom_search_url.substr(begin, custom_search_url.find('/', begin) - begin), custom_search_url};
    return custom_;
  }
  for (auto& e : Engines())
    if (e.id == search_engine) return e;
  return Engines().front();
}

json Settings::ToJson() const {
  json pins = json::array();
  for (auto& p : pinned_sites) pins.push_back({{"title", p.title}, {"url", p.url}});
  return {{"searchEngine", search_engine},
          {"customSearchUrl", custom_search_url},
          {"startup", startup},
          {"bookmarksBar", bookmarks_bar},
          {"snow", snow},
          {"downloadFolder", download_folder},
          {"askDownload", ask_download},
          {"blocking", blocking},
          {"updateFilters", update_filters},
          {"checkUpdates", check_updates},
          {"suspendMinutes", suspend_minutes},
          {"smartscreen", smartscreen},
          {"offerPasswords", offer_passwords},
          {"vaultLockMinutes", vault_lock_minutes},
          {"breachCheck", breach_check},
          {"camera", camera},
          {"microphone", microphone},
          {"location", location},
          {"notifications", notifications},
          {"pinnedSites", pins}};
}

void Settings::Merge(const json& j) {
  if (!j.is_object()) return;
  auto text = [&](const char* key, std::string& out, auto&& valid) {
    if (auto it = j.find(key); it != j.end() && it->is_string() && valid(it->get_ref<const std::string&>()))
      out = it->get<std::string>();
  };
  auto flag = [&](const char* key, bool& out) {
    if (auto it = j.find(key); it != j.end() && it->is_boolean()) out = it->get<bool>();
  };
  auto any = [](const std::string&) { return true; };
  auto policy = [](const std::string& s) { return s == "ask" || s == "block"; };

  text("searchEngine", search_engine, [](const std::string& s) {
    if (s == "custom") return true;
    for (auto& e : Engines())
      if (e.id == s) return true;
    return false;
  });
  text("customSearchUrl", custom_search_url, [](const std::string& s) { return s.empty() || ValidSearchUrl(s); });
  text("startup", startup, [](const std::string& s) { return s == "restore" || s == "newtab"; });
  text("downloadFolder", download_folder, any);
  text("camera", camera, policy);
  text("microphone", microphone, policy);
  text("location", location, policy);
  text("notifications", notifications, policy);
  flag("bookmarksBar", bookmarks_bar);
  flag("snow", snow);
  flag("askDownload", ask_download);
  flag("blocking", blocking);
  flag("updateFilters", update_filters);
  flag("checkUpdates", check_updates);
  flag("smartscreen", smartscreen);
  flag("offerPasswords", offer_passwords);
  flag("breachCheck", breach_check);
  if (auto it = j.find("suspendMinutes"); it != j.end() && it->is_number_integer()) {
    int64_t v = it->get<int64_t>();
    if (v >= 0 && v <= 1440) suspend_minutes = (int)v;
  }
  if (auto it = j.find("vaultLockMinutes"); it != j.end() && it->is_number_integer()) {
    int64_t v = it->get<int64_t>();
    if (v >= 1 && v <= 240) vault_lock_minutes = (int)v;
  }
  if (auto it = j.find("pinnedSites"); it != j.end() && it->is_array()) {
    pinned_sites.clear();
    for (auto& p : *it) {
      if (!p.is_object() || pinned_sites.size() == 24) continue;
      auto title = p.find("title"), url = p.find("url");
      if (title == p.end() || url == p.end() || !title->is_string() || !url->is_string()) continue;
      pinned_sites.push_back({title->get<std::string>(), url->get<std::string>()});
    }
  }
}

Settings Settings::Load(const std::filesystem::path& file) {
  Settings s;
  std::ifstream in(file, std::ios::binary);
  if (!in) return s;
  std::string text((std::istreambuf_iterator<char>(in)), {});
  in.close();
  json j = json::parse(text, nullptr, false);
  if (j.is_object()) {
    s.Merge(j);
  } else {
    auto bad = file;
    bad += L".bad";
    MoveFileExW(file.c_str(), bad.c_str(), MOVEFILE_REPLACE_EXISTING);
  }
  return s;
}

bool Settings::Save(const std::filesystem::path& file) const {
  auto temp = file;
  temp += L".tmp";
  {
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    out << ToJson().dump(2, ' ', false, json::error_handler_t::replace) << '\n';
    out.flush();
    if (!out) return false;
  }
  return MoveFileExW(temp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}

}  // namespace howl
