#include "app/page_agent.h"

#include <algorithm>

#include "app/resources.h"

namespace howl {

static constexpr char kWorld[] = "Howl";

static std::wstring SessionOf(ICoreWebView2DevToolsProtocolEventReceivedEventArgs* args) {
  auto a2 = As<ICoreWebView2DevToolsProtocolEventReceivedEventArgs2>(args);
  return Widen(GetText(a2.Get(), &ICoreWebView2DevToolsProtocolEventReceivedEventArgs2::get_SessionId));
}

void PageAgent::Call(const std::wstring& session, const wchar_t* method, const wchar_t* params,
                     std::function<void(const json&)> done) {
  if (!web_) return;
  std::weak_ptr<PageAgent> weak = weak_from_this();
  web_->CallDevToolsProtocolMethodForSession(
      session.c_str(), method, params,
      Callback<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler>([weak, done](HRESULT hr, LPCWSTR result) {
        if (auto self = weak.lock(); self && done)
          Guard([&] { done(SUCCEEDED(hr) && result ? json::parse(Narrow(result), nullptr, false) : json()); });
        return S_OK;
      }).Get());
}

// Runtime.enable is left out on purpose. Pages can tell when it is on, and sites that look for
// robots turn such visitors away. Without it the engine does not announce new contexts or give
// them bindings, so each document is joined by hand when its frame reports a navigation.
void PageAgent::Prepare(const std::wstring& session, std::function<void()> done) {
  Call(session, L"Page.enable", L"{}", nullptr);
  std::string source = capture_ ? "globalThis.howlCapture=true;" : "globalThis.howlCapture=false;";
  source += EmbeddedFile("agent.js");
  json script = {{"source", source}, {"worldName", kWorld}, {"runImmediately", true}};
  Call(session, L"Page.addScriptToEvaluateOnNewDocument", Widen(script.dump()).c_str(), [done](const json&) {
    if (done) done();
  });
  // Frames of other sites live in other processes and are targets of their own. The filter leaves
  // workers alone.
  Call(session, L"Target.setAutoAttach",
       L"{\"autoAttach\":true,\"waitForDebuggerOnStart\":false,\"flatten\":true,\"filter\":[{\"type\":\"iframe\"}]}", nullptr);
  Call(session, L"Page.getFrameTree", L"{}", [this, session](const json& j) {  // documents that were there before
    if (j.is_object() && j.contains("frameTree")) JoinTree(session, j["frameTree"]);
  });
}

void PageAgent::JoinTree(const std::wstring& session, const json& tree) {
  Join({session, tree.at("frame").at("id")});
  if (tree.contains("childFrames"))
    for (auto& child : tree["childFrames"]) JoinTree(session, child);
}

void PageAgent::Attach(ICoreWebView2* web, bool capture, std::function<void()> ready) {
  capture_ = capture;
  web_ = As<ICoreWebView2_11>(web);
  if (!web_) return ready();
  std::weak_ptr<PageAgent> weak = weak_from_this();
  auto listen = [&](const wchar_t* event, void (*f)(PageAgent&, ICoreWebView2DevToolsProtocolEventReceivedEventArgs*)) {
    ComPtr<ICoreWebView2DevToolsProtocolEventReceiver> receiver;
    EventRegistrationToken token;
    if (FAILED(web_->GetDevToolsProtocolEventReceiver(event, &receiver))) return;
    receiver->add_DevToolsProtocolEventReceived(
        Callback<ICoreWebView2DevToolsProtocolEventReceivedEventHandler>(
            [weak, f](ICoreWebView2*, ICoreWebView2DevToolsProtocolEventReceivedEventArgs* args) {
              if (auto self = weak.lock()) Guard([&] { f(*self, args); });
              return S_OK;
            })
            .Get(),
        &token);
  };
  listen(L"Runtime.bindingCalled", [](PageAgent& self, auto* args) { self.OnBinding(args); });
  listen(L"Page.frameNavigated", [](PageAgent& self, auto* args) {
    json j = json::parse(GetText(args, &ICoreWebView2DevToolsProtocolEventReceivedEventArgs::get_ParameterObjectAsJson), nullptr, false);
    const json& frame = j.at("frame");
    std::wstring session = SessionOf(args);
    if (!frame.contains("parentId"))  // the frames of the old page went with it
      std::erase_if(self.frames_, [&](auto& f) { return f.first.first == session; });
    self.Join({session, frame.at("id")});
    self.events_.fields();
  });
  listen(L"Page.frameDetached", [](PageAgent& self, auto* args) {
    json j = json::parse(GetText(args, &ICoreWebView2DevToolsProtocolEventReceivedEventArgs::get_ParameterObjectAsJson), nullptr, false);
    self.frames_.erase({SessionOf(args), j.at("frameId").get<std::string>()});
    self.events_.fields();
  });
  listen(L"Target.attachedToTarget", [](PageAgent& self, auto* args) {
    json j = json::parse(GetText(args, &ICoreWebView2DevToolsProtocolEventReceivedEventArgs::get_ParameterObjectAsJson), nullptr, false);
    if (j.at("targetInfo").at("type") == "iframe") self.Prepare(Widen(j.at("sessionId").get<std::string>()), nullptr);
  });
  listen(L"Target.detachedFromTarget", [](PageAgent& self, auto* args) {
    json j = json::parse(GetText(args, &ICoreWebView2DevToolsProtocolEventReceivedEventArgs::get_ParameterObjectAsJson), nullptr, false);
    std::wstring session = Widen(j.at("sessionId").get<std::string>());
    std::erase_if(self.frames_, [&](auto& f) { return f.first.first == session; });
    self.events_.fields();
  });
  Prepare(L"", std::move(ready));
}

void PageAgent::Detach() {
  web_ = nullptr;
  frames_.clear();
}

void PageAgent::OnBinding(ICoreWebView2DevToolsProtocolEventReceivedEventArgs* args) {
  LPWSTR raw = nullptr;
  if (FAILED(args->get_ParameterObjectAsJson(&raw)) || !raw) return;
  // What the user typed is cut out before anything else looks at the message.
  SecureBytes username = CutSecret(raw, L":u="), password = CutSecret(raw, L",p=");
  json j = json::parse(Narrow(raw), nullptr, false);
  CoTaskMemFree(raw);
  if (j.value("name", "") != "howlNotify") return;
  std::wstring session = SessionOf(args);
  int context = j.at("executionContextId");
  auto it = std::find_if(frames_.begin(), frames_.end(),
                         [&](auto& f) { return f.first.first == session && f.second.context == context; });
  if (it == frames_.end()) return;
  std::string payload = j.at("payload");
  if (payload.starts_with("fields:")) return Describe(it->first, [this] { events_.fields(); });
  if (!it->second.described || it->second.foreign) return;
  // Not the origin of this moment: a login usually navigates away before the message arrives.
  // The one stored here was the browser's answer while the form was on the screen.
  const std::string origin = it->second.target.origin;
  if (payload.starts_with("login:") && !password.empty()) events_.login(origin, std::move(username), std::move(password));
  else if (payload.starts_with("user:") && !username.empty()) events_.username(origin, std::move(username));
}

// Finds the agent of a frame's current document, gives it its binding and remembers it by object
// id. Context numbers are small integers that every process counts for itself; object ids also
// name the process, so a call to one cannot end up in another document.
void PageAgent::Join(const Key& key) {
  json world = {{"frameId", key.second}, {"worldName", kWorld}};
  Call(key.first, L"Page.createIsolatedWorld", Widen(world.dump()).c_str(), [this, key](const json& made) {
    if (!made.is_object() || !made.contains("executionContextId")) return;
    int context = made["executionContextId"];
    json binding = {{"name", "howlNotify"}, {"executionContextId", context}};
    Call(key.first, L"Runtime.addBinding", Widen(binding.dump()).c_str(), nullptr);
    json start = {{"expression", "(howlAgent.start(),howlAgent)"}, {"contextId", context}, {"silent", true}};
    Call(key.first, L"Runtime.evaluate", Widen(start.dump()).c_str(), [this, key, context](const json& j) {
      if (!j.is_object() || !j.contains("result") || !j["result"].contains("objectId") || j.contains("exceptionDetails")) return;
      Frame& frame = frames_[key];
      frame = {};
      frame.context = context;
      frame.target.object = Widen(j["result"]["objectId"].get<std::string>());
      Describe(key, [this] { events_.fields(); });
    });
  });
}

void PageAgent::Describe(const Key& key, std::function<void()> done) {
  auto it = frames_.find(key);
  if (it == frames_.end()) return done();
  json params = {{"objectId", Narrow(it->second.target.object)},
                 {"functionDeclaration", "function(){return this.describe()}"},
                 {"returnByValue", true},
                 {"silent", true}};
  Call(key.first, L"Runtime.callFunctionOn", Widen(params.dump()).c_str(), [this, key, done](const json& j) {
    auto frame = frames_.find(key);
    if (frame != frames_.end()) {
      const json* value = j.is_object() && j.contains("result") && j["result"].contains("value") ? &j["result"]["value"] : nullptr;
      if (!value || !value->is_object() || j.contains("exceptionDetails")) {
        frames_.erase(frame);  // its document is gone
      } else {
        Target& t = frame->second.target;
        std::string top_origin = events_.origin();
        t.top = value->value("top", false) && key.first.empty();
        t.username = value->value("username", false);
        t.password = value->value("password", false);
        // A frame in another process belongs to another site. For the rest, the top document's
        // origin comes from the browser, and a frame has to claim the same one. A renderer that
        // lies here gains nothing: it already runs the page that this origin's logins go to.
        frame->second.foreign = !key.first.empty() || top_origin.empty() || value->value("origin", "") != top_origin;
        if (!frame->second.foreign) t.origin = top_origin;
        frame->second.described = true;
      }
    }
    done();
  });
}

void PageAgent::DocumentChanged() {
  std::vector<Key> keys;
  for (auto& [key, frame] : frames_) keys.push_back(key);
  for (auto& key : keys) Describe(key, [this] { events_.fields(); });
}

PageAgent::Forms PageAgent::forms() const {
  Forms out = Forms::None;
  for (auto& [key, f] : frames_) {
    if (!f.described || !(f.target.username || f.target.password)) continue;
    if (!f.foreign) return Forms::Usable;
    out = Forms::OtherSite;
  }
  return out;
}
bool PageAgent::password_visible() const {
  return std::any_of(frames_.begin(), frames_.end(), [](auto& f) { return f.second.described && f.second.target.password; });
}

void PageAgent::Targets(std::function<void(std::vector<Target>)> done) {
  std::vector<Key> keys;
  for (auto& [key, frame] : frames_) keys.push_back(key);
  auto left = std::make_shared<size_t>(keys.size());
  auto finish = [this, done] {
    std::vector<Target> out;
    for (auto& [key, f] : frames_)
      if (f.described && !f.foreign && (f.target.username || f.target.password)) out.push_back(f.target);
    // Whole logins before lone user names, the page itself before its frames.
    std::stable_sort(out.begin(), out.end(), [](const Target& a, const Target& b) {
      return std::pair(a.password, a.top) > std::pair(b.password, b.top);
    });
    done(std::move(out));
  };
  if (keys.empty()) return finish();
  for (auto& key : keys)
    Describe(key, [left, finish] {
      if (--*left == 0) finish();
    });
}

void PageAgent::Fill(const Target& target, const SecureBytes& username, const SecureBytes& password,
                     std::function<void(bool, bool)> done) {
  if (!web_ || target.origin.empty() || events_.origin() != target.origin) return done(false, false);
  json params = {{"objectId", Narrow(target.object)},
                 {"functionDeclaration", "function(o,u,p){return this.fill(o,u,p)}"},
                 {"arguments", {{{"value", target.origin}}, {{"value", "@u"}}, {{"value", "@p"}}}},
                 {"returnByValue", true},
                 {"silent", true}};
  std::wstring text = Widen(params.dump());
  auto place = [&text](const wchar_t* marker) {
    size_t at = text.find(marker);
    text.erase(at, 2);
    return at;
  };
  size_t username_at = place(L"@u"), password_at = place(L"@p");
  static const SecureBytes kNothing;
  // The later one first, so that the earlier position still holds.
  SecureBytes half = SpliceHex(text, password_at, target.password ? password : kNothing);
  std::wstring_view view(reinterpret_cast<const wchar_t*>(half.data()), half.size() / sizeof(wchar_t) - 1);
  SecureBytes full = SpliceHex(view, username_at, username);
  Call(L"", L"Runtime.callFunctionOn", reinterpret_cast<const wchar_t*>(full.data()), [done](const json& j) {
    const json value = j.is_object() && j.contains("result") ? j["result"].value("value", json::object()) : json::object();
    done(value.value("username", false), value.value("password", false));
  });
}

}  // namespace howl
