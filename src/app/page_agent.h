#pragma once
#include <functional>
#include <map>
#include <vector>

#include "app/common.h"
#include "core/secret.h"

namespace howl {

// Howl's end of ui/src/agent.ts. The script is put into an isolated world of every frame over
// the DevTools protocol, including frames that live in other processes, and answers over a
// binding that exists only in that world.
class PageAgent : public std::enable_shared_from_this<PageAgent> {
 public:
  struct Events {
    // The origin of the top document as the browser process knows it, or "" if logins must not
    // be used there. Asked again each time; the page is never asked.
    std::function<std::string()> origin;
    std::function<void()> fields;  // what `state` reports may have changed
    std::function<void(const std::string& origin, SecureBytes username)> username;
    std::function<void(const std::string& origin, SecureBytes username, SecureBytes password)> login;
  };
  enum class Forms { None, Usable, OtherSite };  // OtherSite: only in a frame of another site

  // One document that can be filled. The object id names that document's agent for as long as the
  // document lives, in that process only; after a navigation it is dead, and so is every call.
  struct Target {
    std::wstring object;
    std::string origin;
    bool top = false, username = false, password = false;
  };

  explicit PageAgent(Events events) : events_(std::move(events)) {}
  // `ready` runs once the script is in place for the next navigation.
  void Attach(ICoreWebView2* web, bool capture, std::function<void()> ready);
  void Detach();
  void DocumentChanged();
  Forms forms() const;
  bool password_visible() const;

  // Asks every known document again and returns those that may be filled, the top one first.
  void Targets(std::function<void(std::vector<Target>)> done);
  void Fill(const Target& target, const SecureBytes& username, const SecureBytes& password,
            std::function<void(bool username, bool password)> done);

 private:
  struct Frame {
    int context = 0;
    Target target;
    bool foreign = false, described = false;
  };
  using Key = std::pair<std::wstring, std::string>;  // DevTools session and frame id
  void Prepare(const std::wstring& session, std::function<void()> done);
  void Call(const std::wstring& session, const wchar_t* method, const wchar_t* params, std::function<void(const json&)> done);
  void OnBinding(ICoreWebView2DevToolsProtocolEventReceivedEventArgs* args);
  void Join(const Key& key);  // the document that is in this frame now
  void JoinTree(const std::wstring& session, const json& tree);
  void Describe(const Key& key, std::function<void()> done);

  Events events_;
  bool capture_ = false;
  ComPtr<ICoreWebView2_11> web_;
  std::map<Key, Frame> frames_;
};

}  // namespace howl
