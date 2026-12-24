#pragma once
#include <string>
#include <vector>

namespace howl {

struct SessionTab {
  std::string url, title;
  bool pinned = false, muted = false;
  bool operator==(const SessionTab&) const = default;
};
struct SessionWindow {
  int x = 0, y = 0, width = 0, height = 0;  // restored bounds; width 0 means "let Windows choose"
  bool maximized = false;
  int active = 0;
  std::vector<SessionTab> tabs;
  bool operator==(const SessionWindow&) const = default;
};
using Session = std::vector<SessionWindow>;

// Drops windows without tabs, puts pinned tabs first and keeps `active` on the same tab.
Session NormalizeSession(Session session);

// Where a tab may land when dragged to `target`: pinned tabs stay left of the others.
int ClampTabIndex(int target, bool pinned, int pinned_count, int tab_count);

}  // namespace howl
