#include "core/session.h"

#include <algorithm>

namespace howl {

Session NormalizeSession(Session session) {
  std::erase_if(session, [](const SessionWindow& w) { return w.tabs.empty(); });
  for (auto& w : session) {
    int count = (int)w.tabs.size();
    w.active = std::clamp(w.active, 0, count - 1);
    std::vector<SessionTab> ordered;
    int active = 0;
    for (bool pinned : {true, false}) {
      for (int i = 0; i < count; i++) {
        if (w.tabs[i].pinned != pinned) continue;
        if (i == w.active) active = (int)ordered.size();
        ordered.push_back(w.tabs[i]);
      }
    }
    w.tabs = std::move(ordered);
    w.active = active;
  }
  return session;
}

int ClampTabIndex(int target, bool pinned, int pinned_count, int tab_count) {
  int low = pinned ? 0 : pinned_count;
  int high = pinned ? pinned_count - 1 : tab_count - 1;
  return std::clamp(target, low, (std::max)(low, high));
}

}  // namespace howl
