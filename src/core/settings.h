#pragma once
#include <filesystem>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace howl {

struct SearchEngine {
  std::string id, name, url;  // url holds "%s" where the terms go
};
struct PinnedSite {
  std::string title, url;
};

struct Settings {
  std::string search_engine = "duckduckgo";
  std::string custom_search_url;  // used when search_engine is "custom"
  std::string startup = "restore";  // "restore" or "newtab"
  bool bookmarks_bar = false;
  bool snow = false;  // on the start page
  std::string download_folder;  // empty: the user's Downloads folder
  bool ask_download = false;
  bool blocking = true;
  bool update_filters = true;
  bool check_updates = true;  // for new versions of Howl; installing one is always a choice
  int suspend_minutes = 15;  // 0: never
  bool smartscreen = false;
  bool offer_passwords = true;  // to save logins in the vault
  int vault_lock_minutes = 10;  // 1 to 240
  bool breach_check = false;
  // What to do when a site without a saved choice asks: "ask" or "block".
  std::string camera = "ask", microphone = "ask", location = "ask", notifications = "ask";
  std::vector<PinnedSite> pinned_sites;

  nlohmann::json ToJson() const;
  // Unknown keys and values of the wrong type or out of range are ignored.
  void Merge(const nlohmann::json& j);

  const SearchEngine& Engine() const;
  static const std::vector<SearchEngine>& Engines();

  // A damaged file is kept as settings.json.bad and defaults are used.
  static Settings Load(const std::filesystem::path& file);
  bool Save(const std::filesystem::path& file) const;

 private:
  mutable SearchEngine custom_;
};

}  // namespace howl
