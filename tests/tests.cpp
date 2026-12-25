#define DOCTEST_CONFIG_IMPLEMENT
#include <doctest.h>
#include <windows.h>

#include <chrono>
#include <filesystem>
#include <fstream>

#include "core/address.h"
#include "core/bookmark_file.h"
#include "core/filter.h"
#include "core/secret.h"
#include "core/session.h"
#include "core/settings.h"
#include "core/storage.h"
#include "core/text.h"
#include "core/update.h"

using namespace howl;

int main(int argc, char** argv) {
  InitCrypto();
  return doctest::Context(argc, argv).run();
}

namespace fs = std::filesystem;

static std::string ReadList(const char* name) {
  std::ifstream in(fs::path(LISTS_DIR) / name, std::ios::binary);
  REQUIRE(in);
  return {(std::istreambuf_iterator<char>(in)), {}};
}

static std::shared_ptr<const PublicSuffixes> Suffixes() {
  static auto s = [] {
    auto p = std::make_shared<PublicSuffixes>();
    p->Load(ReadList("public_suffix_list.dat"));
    return p;
  }();
  return s;
}

struct TempDir {
  fs::path path = fs::temp_directory_path() / ("prospect-test-" + std::to_string(GetCurrentProcessId()));
  TempDir() { fs::create_directories(path); }
  ~TempDir() {
    std::error_code ec;
    fs::remove_all(path, ec);
  }
};

TEST_CASE("public suffixes") {
  auto& s = *Suffixes();
  CHECK(s.RegistrableDomain("www.example.com") == "example.com");
  CHECK(s.RegistrableDomain("a.b.example.co.uk") == "example.co.uk");
  CHECK(s.RegistrableDomain("co.uk") == "co.uk");
  CHECK(s.RegistrableDomain("alice.github.io") == "alice.github.io");
  CHECK(s.RegistrableDomain("a.b.c.kawasaki.jp") == "b.c.kawasaki.jp");  // *.kawasaki.jp
  CHECK(s.RegistrableDomain("www.city.kawasaki.jp") == "city.kawasaki.jp");  // !city.kawasaki.jp
  CHECK(s.RegistrableDomain("10.0.0.1") == "10.0.0.1");
  CHECK(s.RegistrableDomain("a.b.unknowntld") == "b.unknowntld");
}

TEST_CASE("address parsing: URLs") {
  auto url = [](const char* in, const char* out, bool guessed = false) {
    CAPTURE(in);
    auto a = ParseAddress(in, *Suffixes());
    CHECK(a.kind == AddressKind::Url);
    CHECK(a.text == out);
    CHECK(a.scheme_guessed == guessed);
  };
  url("example.com", "https://example.com", true);
  url("  Example.COM/Path?q=A B ", "https://example.com/Path?q=A%20B", true);
  url("example.com:8443/x", "https://example.com:8443/x", true);
  url("HTTP://example.com", "http://example.com");
  url("https://example.com/a b", "https://example.com/a%20b");
  url("localhost", "http://localhost");
  url("localhost:3000/app", "http://localhost:3000/app");
  url("127.0.0.1:8080", "http://127.0.0.1:8080");
  url("[::1]:8080/x", "http://[::1]:8080/x");
  url("router/", "http://router/");
  url("nas:5000", "http://nas:5000");
  url("printer.internal/", "https://printer.internal/", true);
  url("m\xC3\xBCnchen.de", "https://xn--mnchen-3ya.de", true);
  url("about:blank", "about:blank");
  url("view-source:https://example.com", "view-source:https://example.com");
  url("C:\\Users\\me\\a #1.html", "file:///C:/Users/me/a%20%231.html");
  url("\\\\server\\share\\x.pdf", "file://server/share/x.pdf");
  url("howl://settings", "howl://settings");
}

TEST_CASE("address parsing: searches") {
  auto search = [](const char* in, const char* out) {
    CAPTURE(in);
    auto a = ParseAddress(in, *Suffixes());
    CHECK(a.kind == AddressKind::Search);
    CHECK(a.text == out);
  };
  search("gold vein", "gold vein");
  search("howl", "howl");
  search("what is example.com", "what is example.com");
  search("example.com review", "example.com review");
  search("? example.com", "example.com");
  search("3.14", "3.14");
  search("1.2.3", "1.2.3");
  search("999.1.1.1", "999.1.1.1");
  search("node.js", "node.js");
  search("std::vector", "std::vector");
  search("tcp/ip", "tcp/ip");
  search("me@example.com", "me@example.com");
  search("site:example.com gold", "site:example.com gold");
  search("javascript:alert(1)", "javascript:alert(1)");
  search("example.com:99999", "example.com:99999");
  search("https://", "https://");
  CHECK(ParseAddress("   ", *Suffixes()).kind == AddressKind::Empty);
  CHECK(ParseAddress("?", *Suffixes()).kind == AddressKind::Empty);
}

TEST_CASE("search and origin helpers") {
  CHECK(SearchUrl("https://s.test/?q=%s&x=1", "a&b c%") == "https://s.test/?q=a%26b%20c%25&x=1");
  CHECK(OriginOf("https://User@Example.com:443/x") == "https://example.com");
  CHECK(OriginOf("http://example.com:8080/x") == "http://example.com:8080");
  CHECK(HostOf("https://example.com@evil.test/") == "evil.test");
  CHECK(HostOf("https://example.com\\@evil.test/") == "example.com");
  CHECK(PercentDecodeUtf8("/%E2%82%AC/%20/%2") == "/\xE2\x82\xAC/%20/%2");
}

static FilterEngine Engine(std::string_view rules) {
  return FilterEngine(Suffixes(), {rules});
}

TEST_CASE("filter matching: patterns") {
  auto e = Engine(
      "! comment\n||ads.example^\n/banner/*/img^\n|https://start.test/x\nswf|\n||wild.test/*/track.js\n"
      "||exact.test^$match-case\n/ad[0-9]+\\.png/\n");
  auto hit = [&](const char* url) { return e.ShouldBlock(url, "site.test", kScript); };
  CHECK(hit("https://ads.example/x.js"));
  CHECK(hit("https://sub.ads.example:8080/x.js"));
  CHECK(hit("https://ADS.example"));
  CHECK_FALSE(hit("https://badads.example/x.js"));
  CHECK_FALSE(hit("https://ads.example.com/x.js"));
  CHECK_FALSE(hit("https://site.test/?u=https://ads.example/"));
  CHECK(hit("https://cdn.test/banner/foo/img?x"));
  CHECK(hit("https://cdn.test/banner/foo/bar/img"));
  CHECK_FALSE(hit("https://cdn.test/banner/foo/imgraph"));
  CHECK(hit("https://start.test/xyz"));
  CHECK_FALSE(hit("https://other.test/?https://start.test/x"));
  CHECK(hit("https://cdn.test/movie.swf"));
  CHECK_FALSE(hit("https://cdn.test/movie.swf?x"));
  CHECK(hit("https://wild.test/a/b/track.js"));
  CHECK(hit("https://cdn.test/ad42.png"));
  CHECK_FALSE(hit("https://cdn.test/ad.png"));
  CHECK_FALSE(hit("data:text/plain,ads.example"));
}

TEST_CASE("filter matching: options") {
  auto e = Engine(
      "||third.test^$third-party\n||first.test^$~third-party\n||img.test^$image\n||noimg.test^$~image\n"
      "||dom.test^$domain=a.test|~x.a.test\n||pop.test^$popup\n||doc.test^$document\n||csp.test^$csp=script-src\n");
  CHECK(e.ShouldBlock("https://third.test/a", "site.test", kScript));
  CHECK_FALSE(e.ShouldBlock("https://third.test/a", "www.third.test", kScript));
  CHECK(e.ShouldBlock("https://cdn.first.test/a", "first.test", kScript));
  CHECK_FALSE(e.ShouldBlock("https://first.test/a", "site.test", kScript));
  CHECK(e.ShouldBlock("https://img.test/a", "site.test", kImage));
  CHECK_FALSE(e.ShouldBlock("https://img.test/a", "site.test", kScript));
  CHECK_FALSE(e.ShouldBlock("https://noimg.test/a", "site.test", kImage));
  CHECK(e.ShouldBlock("https://noimg.test/a", "site.test", kXhr));
  CHECK(e.ShouldBlock("https://dom.test/a", "a.test", kScript));
  CHECK(e.ShouldBlock("https://dom.test/a", "www.a.test", kScript));
  CHECK_FALSE(e.ShouldBlock("https://dom.test/a", "x.a.test", kScript));
  CHECK_FALSE(e.ShouldBlock("https://dom.test/a", "b.test", kScript));
  CHECK(e.ShouldBlock("https://pop.test/a", "site.test", kPopup));
  CHECK_FALSE(e.ShouldBlock("https://pop.test/a", "site.test", kScript));
  CHECK(e.ShouldBlock("https://doc.test/a", "site.test", kDocument));
  CHECK_FALSE(e.ShouldBlock("https://csp.test/a", "site.test", kScript));
}

// An expression is only tried on URLs that contain the text it needs. These would break if that
// text were read out of it wrongly.
TEST_CASE("filter matching: expressions") {
  auto hit = [](std::string_view rule, const char* url) {
    return Engine(rule).ShouldBlock(url, "site.test", kScript);
  };
  CHECK(hit("/ads?[0-9]\\.js/", "https://cdn.test/ad1.js"));
  CHECK(hit("/ads?[0-9]\\.js/", "https://cdn.test/ADS1.JS"));
  CHECK(hit("/(foo|bar)-unit\\d+/", "https://cdn.test/bar-unit7"));
  CHECK_FALSE(hit("/(foo|bar)-unit\\d+/", "https://cdn.test/baz-unit7"));
  CHECK(hit("/first\\d|second\\d/", "https://cdn.test/second2"));
  CHECK(hit("/track(er)?[a-z]{0,2}x{0,1}\\/go/", "https://cdn.test/track/go"));
  CHECK(hit("/pi+xel\\d/", "https://cdn.test/piiixel1"));
  CHECK(hit("/\\x61dv\\d/", "https://cdn.test/adv1"));
  CHECK(hit("/[(|]?a\\.b[)]*c\\d/", "https://cdn.test/a.bc1"));
}

TEST_CASE("filter matching: several lists, and rules without a word to look up") {
  std::string first = "||one.test^\n-banner-*$domain=a.test|~x.a.test\n@@||one.test/ok/\n", second = "||two.test^\n@@||two.test^$domain=y.x.a.test\n";
  FilterEngine e(Suffixes(), {first, second});
  CHECK(e.rule_count() == 5);
  CHECK(e.ShouldBlock("https://one.test/a", "site.test", kScript));
  CHECK_FALSE(e.ShouldBlock("https://one.test/ok/a", "site.test", kScript));
  CHECK(e.ShouldBlock("https://two.test/a", "x.a.test", kScript));
  CHECK_FALSE(e.ShouldBlock("https://two.test/a", "y.x.a.test", kScript));
  CHECK(e.ShouldBlock("https://cdn.test/my-banner-1.js", "www.a.test", kScript));
  CHECK_FALSE(e.ShouldBlock("https://cdn.test/my-banner-1.js", "y.x.a.test", kScript));
  CHECK_FALSE(e.ShouldBlock("https://cdn.test/my-banner-1.js", "aa.test", kScript));
  CHECK(FilterEngine(Suffixes(), {}).ShouldBlock("https://one.test/", "a.test", kScript) == false);
}

TEST_CASE("filter matching: exceptions") {
  auto e = Engine("||ads.test^\n@@||ads.test/ok/$domain=good.test\n||evil.test^$important\n@@||evil.test^\n");
  CHECK(e.ShouldBlock("https://ads.test/ok/a.js", "site.test", kScript));
  CHECK_FALSE(e.ShouldBlock("https://ads.test/ok/a.js", "good.test", kScript));
  CHECK(e.ShouldBlock("https://ads.test/a.js", "good.test", kScript));
  CHECK(e.ShouldBlock("https://evil.test/a.js", "good.test", kScript));
}

TEST_CASE("filter matching: element hiding") {
  auto e = Engine(
      "##.generic\nexample.com,other.test##.ad\nexample.com#@#.ad\nexample.com##.box > a\n"
      "example.com,~sub.example.com##.not-sub\nexample.com##x{}body\nexample.com#?#.ext:has(b)\n");
  auto s = e.HiddenSelectors("sub.example.com");
  CHECK(s == std::vector<std::string>{".box > a"});
  CHECK(e.HiddenSelectors("other.test") == std::vector<std::string>{".ad"});
  CHECK(e.HiddenSelectors("example.com").size() == 2);
  CHECK(e.HiddenSelectors("nothing.test").empty());
}

TEST_CASE("bundled lists load and are fast enough") {
  std::string easylist = ReadList("easylist.txt"), easyprivacy = ReadList("easyprivacy.txt");
  auto t0 = std::chrono::steady_clock::now();
  FilterEngine e(Suffixes(), {easylist, easyprivacy});
  auto t1 = std::chrono::steady_clock::now();
  CHECK(e.rule_count() > 50000);
  CHECK(e.ShouldBlock("https://securepubads.g.doubleclick.net/tag/js/gpt.js", "news.test", kScript));
  CHECK(e.ShouldBlock("https://www.google-analytics.com/analytics.js", "news.test", kScript));
  CHECK_FALSE(e.ShouldBlock("https://upload.wikimedia.org/wikipedia/commons/a/a9/Example.jpg", "en.wikipedia.org", kImage));
  CHECK_FALSE(e.ShouldBlock("https://github.githubassets.com/assets/app-1234.js", "github.com", kScript));
  auto t2 = std::chrono::steady_clock::now();
  for (int i = 0; i < 10000; i++)
    e.ShouldBlock("https://cdn.shop.test/assets/v2/images/products/12345/main-large.jpg?width=600&v=" + std::to_string(i),
                  "www.shop.test", kImage);
  auto t3 = std::chrono::steady_clock::now();
  using namespace std::chrono;
  MESSAGE("rules: " << e.rule_count() << ", load: " << duration_cast<milliseconds>(t1 - t0).count()
                    << " ms, per request: " << duration_cast<nanoseconds>(t3 - t2).count() / 10000 / 1000.0 << " us");
}

TEST_CASE("session: normalizing") {
  SessionWindow empty;
  SessionWindow w;
  w.tabs = {{"a", "A"}, {"b", "B", true}, {"c", "C"}, {"d", "D", true}};
  w.active = 2;
  auto s = NormalizeSession({empty, w});
  REQUIRE(s.size() == 1);
  CHECK(s[0].tabs[0].url == "b");
  CHECK(s[0].tabs[1].url == "d");
  CHECK(s[0].tabs[2].url == "a");
  CHECK(s[0].tabs[s[0].active].url == "c");
  w.active = 99;
  s = NormalizeSession({w});
  CHECK(s[0].tabs[s[0].active].url == "d");
}

TEST_CASE("session: tab moves respect pins") {
  CHECK(ClampTabIndex(0, false, 2, 5) == 2);
  CHECK(ClampTabIndex(9, false, 2, 5) == 4);
  CHECK(ClampTabIndex(4, true, 2, 5) == 1);
  CHECK(ClampTabIndex(-3, true, 2, 5) == 0);
}

TEST_CASE("session: survives a reopen, and an unfinished write") {
  TempDir dir;
  auto file = Narrow((dir.path / L"s.db").wstring());
  SessionWindow w{10, 20, 1200, 800, true, 1, {{"https://a.test/", "A", true, true}, {"https://b.test/", "B"}}};
  SessionWindow w2{0, 0, 0, 0, false, 0, {{"https://c.test/", "C"}}};
  {
    Storage st(file);
    st.SaveSession({w2});
    st.SaveSession({w, w2});
  }
  {
    Storage st(file);
    CHECK(st.LoadSession() == Session{w, w2});
  }
  {
    // A process that dies mid-transaction must leave the previous session in place.
    Database raw(file);
    raw.Exec("BEGIN IMMEDIATE; DELETE FROM session_tab; DELETE FROM session_window;");
  }
  Storage st(file);
  CHECK(st.LoadSession() == Session{w, w2});
}

TEST_CASE("storage: history") {
  Storage st(":memory:");
  st.AddVisit("https://a.test/", "Alpha", false, 1000);
  st.AddVisit("https://b.test/50%_off", "Beta", false, 2000);
  st.AddVisit("https://a.test/", "", true, 3000);
  auto all = st.History("", INT64_MAX, 10);
  REQUIRE(all.size() == 3);
  CHECK(all[0].url == "https://a.test/");
  CHECK(all[0].title == "Alpha");
  CHECK(st.History("", 3000, 10).size() == 2);
  CHECK(st.History("50%_", INT64_MAX, 10).size() == 1);
  CHECK(st.History("%", INT64_MAX, 10).size() == 1);
  CHECK(st.History("test ALPHA", INT64_MAX, 10).size() == 2);
  st.DeleteVisits({all[0].visit_id});
  CHECK(st.History("", INT64_MAX, 10).size() == 2);
  st.SetIcon("b.test", "png");
  st.DeleteHistoryRange(1500, 2500);
  CHECK(st.Icon("b.test").empty());
  auto rest = st.History("", INT64_MAX, 10);
  REQUIRE(rest.size() == 1);
  CHECK(rest[0].time == 1000);
  CHECK(st.Suggest("beta", 5, 4000).empty());
}

TEST_CASE("storage: suggestions rank by address, use and bookmarks") {
  Storage st(":memory:");
  int64_t now = 100 * 86400000ll;
  for (int i = 0; i < 5; i++) st.AddVisit("https://news.test/git-story", "A story about git", false, now);
  st.AddVisit("https://github.com/", "GitHub", true, now);
  st.AddVisit("https://www.github.com/x/y", "x/y", false, now - 86400000);
  st.AddBookmark(kBookmarksBar, false, "Git book", "https://book.test/git");
  auto s = st.Suggest("git", 10, now);
  REQUIRE(s.size() == 4);
  CHECK(s[0].url == "https://github.com/");
  CHECK(std::count_if(s.begin(), s.end(), [](auto& x) { return x.bookmark; }) == 1);
  CHECK(st.Suggest("git", 2, now).size() == 2);
  CHECK(st.Suggest("' OR 1=1 --", 5, now).empty());
}

TEST_CASE("storage: bookmarks") {
  Storage st(":memory:");
  int64_t folder = st.AddBookmark(kBookmarksBar, true, "Folder", "");
  int64_t inner = st.AddBookmark(folder, true, "Inner", "");
  int64_t a = st.AddBookmark(kBookmarksBar, false, "A", "https://a.test/");
  int64_t b = st.AddBookmark(kBookmarksBar, false, "B", "https://b.test/", 0);
  auto order = [&](int64_t parent) {
    std::vector<int64_t> out;
    for (auto& x : st.Bookmarks())
      if (x.parent == parent) out.push_back(x.id);
    return out;
  };
  CHECK(order(kBookmarksBar) == std::vector<int64_t>{b, folder, a});
  CHECK(st.MoveBookmark(a, kBookmarksBar, 0));
  CHECK(order(kBookmarksBar) == std::vector<int64_t>{a, b, folder});
  CHECK(st.MoveBookmark(b, inner, 0));
  CHECK_FALSE(st.MoveBookmark(folder, inner, 0));
  CHECK_FALSE(st.MoveBookmark(a, b, 0));  // not a folder
  CHECK_FALSE(st.MoveBookmark(kBookmarksBar, folder, 0));
  st.EditBookmark(b, "B2", "https://b2.test/");
  REQUIRE(st.FindBookmark("https://b2.test/"));
  CHECK(st.FindBookmark("https://b2.test/")->title == "B2");
  st.DeleteBookmark(folder);
  CHECK_FALSE(st.FindBookmark("https://b2.test/"));
  st.DeleteBookmark(kBookmarksBar);
  CHECK(st.Bookmarks().size() == 3);
}

static ImportedBookmark Link(const char* title, const char* url) { return {false, title, url, {}}; }

TEST_CASE("bookmarks of Chrome and its relatives") {
  auto b = ParseChromiumBookmarks(R"x({"checksum":"x","roots":{
    "bookmark_bar":{"type":"folder","name":"Bookmarks bar","children":[
      {"type":"url","name":"A \u00e9\n b","url":"https://a.test/"},
      {"type":"folder","name":"Work","children":[{"type":"url","name":"B","url":"http://b.test/x?y#z"},
        {"type":"folder","name":"Empty","children":[]}]},
      {"type":"folder","name":"Only scripts","children":[{"type":"url","name":"S","url":"javascript:alert(1)"}]},
      {"type":"url","name":"Settings","url":"chrome://settings/"}, 7, {"type":"url"}]},
    "other":{"type":"folder","children":[{"type":"url","name":"F","url":"file:///C:/a.html"}]},
    "synced":{"type":"folder","children":[{"type":"url","name":"M","url":"https://m.test/"}]}},"version":1})x");
  REQUIRE(b.bar.size() == 2);
  CHECK(b.bar[0].title == "A \xC3\xA9 b");
  CHECK(b.bar[1].title == "Work");
  REQUIRE(b.bar[1].items.size() == 1);
  CHECK(b.bar[1].items[0].url == "http://b.test/x?y#z");
  REQUIRE(b.other.size() == 2);
  CHECK(b.other[1].title == "Mobile bookmarks");
  CHECK(b.unusable == 3);
  for (const char* bad : {"", "{}", "[1]", "{\"roots\":3}", "{\"roots\":{"}) CHECK_THROWS(ParseChromiumBookmarks(bad));

  std::string deep = R"({"roots":{"other":)";
  for (int i = 0; i < 50000; i++) deep += R"({"type":"folder","children":[)";
  deep += R"({"type":"url","url":"https://a.test/"})";
  for (int i = 0; i < 50000; i++) deep += "]}";
  CHECK(ParseChromiumBookmarks(deep + "}}").other.empty());
}

TEST_CASE("bookmarks from an exported file") {
  auto b = ParseBookmarkHtml(R"x(<!DOCTYPE NETSCAPE-Bookmark-file-1>
<!-- <A HREF="https://comment.test/">no</A> -->
<TITLE>Bookmarks</TITLE><H1>Bookmarks</H1>
<DL><p>
  <DT><H3 ADD_DATE="1" PERSONAL_TOOLBAR_FOLDER="true">Bookmarks bar</H3>
  <DL><p>
    <DT><A HREF="https://a.test/?x=1&amp;y=2" ICON="data:image/png;base64,a>b">A &lt;b&gt; &#39;q&#39; &#x1F43A; &unknown; &</A>
    <DT><H3>Folder</H3>
    <DL><p>
      <DT><a href='https://b.test/'>B</a>
      <DD>A description
    </DL><p>
    <DT><A HREF="https://c.test/">C</A>
  </DL><p>
  <DT><H3>Other</H3>
  <DL><p><DT><A HREF="javascript:void(0)">S</A><DT><A HREF="https://d.test/">D</A></DL><p>
  <DT><A HREF="https://e.test/">E</A>
</DL><p>)x");
  REQUIRE(b.bar.size() == 3);
  CHECK(b.bar[0].url == "https://a.test/?x=1&y=2");
  CHECK(b.bar[0].title == "A <b> 'q' \xF0\x9F\x90\xBA &unknown; &");
  REQUIRE(b.bar[1].items.size() == 1);
  CHECK(b.bar[1].items[0].url == "https://b.test/");
  CHECK(b.bar[2].title == "C");
  REQUIRE(b.other.size() == 2);
  CHECK(b.other[0].items.at(0).title == "D");
  CHECK(b.other[1].title == "E");
  CHECK(b.unusable == 1);

  CHECK_THROWS(ParseBookmarkHtml("<html><a href=\"https://a.test/\">A web page</a>"));
  const std::string start = "<!DOCTYPE NETSCAPE-Bookmark-file-1>";
  for (const char* cut : {"", "<", "<A HREF=\"https://a.test/", "<A HREF>x</A>", "</DL></DL></DL>", "<DL><DT><H3>x", "<!--", "<A HREF=https://a.test/ =>"})
    CHECK(ParseBookmarkHtml(start + cut).other.empty());
  CHECK(ParseBookmarkHtml(start + "</DL><A HREF=https://a.test/>\xFF</A>").other.at(0).title == "\xEF\xBF\xBD");
  std::string deep = start;
  for (int i = 0; i < 100000; i++) deep += "<DT><H3>x</H3><DL>";
  CHECK(ParseBookmarkHtml(deep + "<A HREF=https://a.test/>A</A>").other.size() == 1);
}

TEST_CASE("bookmarks of Firefox") {
  auto file = fs::temp_directory_path() / ("howl-places-" + std::to_string(GetCurrentProcessId()) + ".sqlite");
  {
    Database db(file.string());
    db.Exec(R"(CREATE TABLE moz_places(id INTEGER PRIMARY KEY, url LONGVARCHAR);
      CREATE TABLE moz_bookmarks(id INTEGER PRIMARY KEY, type INTEGER, fk INTEGER, parent INTEGER, position INTEGER, title LONGVARCHAR, guid TEXT);
      INSERT INTO moz_places VALUES(1,'https://a.test/'),(2,'https://b.test/'),(3,'place:sort=8'),(4,'about:config'),(5,'https://phone.test/');
      INSERT INTO moz_bookmarks VALUES(1,2,NULL,0,0,'','root________'),(2,2,NULL,1,0,'menu','menu________'),(3,2,NULL,1,1,'toolbar','toolbar_____'),
        (4,2,NULL,1,2,'tags','tags________'),(5,2,NULL,1,3,'unfiled','unfiled_____'),(6,2,NULL,1,4,'mobile','mobile______'),
        (10,1,2,3,1,'B','aaaaaaaaaaaa'),(11,1,1,3,0,'A','aaaaaaaaaaab'),(12,3,NULL,3,2,NULL,'aaaaaaaaaaac'),(13,1,3,3,3,'Most visited','aaaaaaaaaaad'),
        (14,2,NULL,2,0,'Folder','aaaaaaaaaaae'),(15,1,2,14,0,NULL,'aaaaaaaaaaaf'),(16,1,4,5,0,'Config','aaaaaaaaaaag'),
        (17,2,NULL,4,0,'a tag','aaaaaaaaaaah'),(18,1,1,17,0,NULL,'aaaaaaaaaaai'),(19,1,5,6,0,'P','aaaaaaaaaaaj');)");
  }
  auto b = ReadFirefoxBookmarks(file.string());
  fs::remove(file);
  REQUIRE(b.bar.size() == 2);
  CHECK(b.bar[0].title == "A");
  CHECK(b.bar[1].title == "B");
  REQUIRE(b.other.size() == 2);
  CHECK(b.other[0].items.at(0).url == "https://b.test/");
  CHECK(b.other[1].title == "Mobile bookmarks");
  CHECK(b.unusable == 1);
  CHECK_THROWS(ReadFirefoxBookmarks(":memory:"));
}

TEST_CASE("storage: importing bookmarks") {
  Storage st(":memory:");
  int64_t mine = st.AddBookmark(kBookmarksBar, false, "Mine", "https://mine.test/");
  int64_t work = st.AddBookmark(kBookmarksBar, true, "Work", "");
  ImportedBookmarks from;
  from.bar = {Link("A", "https://a.test/"), {true, "Work", "", {Link("B", "https://b.test/"), {true, "Deep", "", {Link("A too", "https://a.test/")}}}},
              Link("Mine elsewhere", "https://mine.test/")};
  from.other = {Link("C", "https://c.test/")};
  auto first = st.ImportBookmarks(from);
  CHECK(first.added == 4);  // one address may be in two folders of the other browser
  CHECK(first.known == 1);
  auto all = st.Bookmarks();
  auto in = [&](int64_t parent) {
    std::vector<std::string> out;
    for (auto& b : all)
      if (b.parent == parent) out.push_back(b.title);
    return out;
  };
  CHECK(in(kBookmarksBar) == std::vector<std::string>{"Mine", "Work", "A"});
  CHECK(in(work) == std::vector<std::string>{"B", "Deep"});
  CHECK(in(kOtherBookmarks) == std::vector<std::string>{"C"});

  auto again = st.ImportBookmarks(from);
  CHECK(again.added == 0);
  CHECK(again.known == 5);
  CHECK(st.Bookmarks().size() == all.size());

  // Moved bookmarks stay where they were put, and their old folder does not return.
  for (auto& b : all)
    if (b.title == "B" || b.title == "A too") st.MoveBookmark(b.id, kOtherBookmarks, -1);
  st.DeleteBookmark(work);
  CHECK(st.ImportBookmarks(from).added == 0);
  CHECK(st.Bookmarks().size() == all.size() - 2);
  CHECK(st.FindBookmark("https://mine.test/")->id == mine);
}

TEST_CASE("storage: per-site choices and downloads") {
  Storage st(":memory:");
  CHECK_FALSE(st.Permission("https://a.test", "camera"));
  st.SetPermission("https://a.test", "camera", false);
  CHECK(st.Permission("https://a.test", "camera") == false);
  st.SetPermission("https://a.test", "camera", std::nullopt);
  CHECK(st.Permissions().empty());
  st.SetBlockingDisabled("a.test", true);
  CHECK(st.BlockingDisabled("a.test"));
  st.SetZoom("a.test", 1.25);
  CHECK(st.Zoom("a.test") == 1.25);
  st.ClearSiteSettings();
  CHECK_FALSE(st.BlockingDisabled("a.test"));
  CHECK(st.Zoom("a.test") == 0);

  DownloadRecord d{0, "https://a.test/f.zip", "C:\\f.zip", 100, 40, "failed", 5000};
  d.id = st.AddDownload(d);
  d.received = 100;
  d.state = "complete";
  st.UpdateDownload(d);
  REQUIRE(st.Downloads(10).size() == 1);
  CHECK(st.Downloads(10)[0].state == "complete");
  st.DeleteDownloadRange(0, 5001);
  CHECK(st.Downloads(10).empty());
}

TEST_CASE("settings: round trip, bad values, damaged file") {
  TempDir dir;
  auto file = dir.path / L"settings.json";
  Settings s;
  s.search_engine = "brave";
  s.suspend_minutes = 0;
  s.pinned_sites = {{"A", "https://a.test/"}};
  REQUIRE(s.Save(file));
  auto loaded = Settings::Load(file);
  CHECK(loaded.ToJson() == s.ToJson());
  loaded.Merge({{"searchEngine", "nope"}, {"suspendMinutes", -5}, {"vaultLockMinutes", 0}, {"blocking", "yes"}, {"camera", "allow"}});
  CHECK(loaded.ToJson() == s.ToJson());
  loaded.Merge({{"searchEngine", "custom"}, {"customSearchUrl", "https://find.test/?q=%s"}});
  CHECK(loaded.Engine().name == "find.test");
  std::ofstream(file) << "{ broken";
  CHECK(Settings::Load(file).search_engine == "duckduckgo");
  CHECK(fs::exists(dir.path / L"settings.json.bad"));
}

TEST_CASE("updates: which version is newer") {
  CHECK(IsNewer("1.0.1", "1.0.0"));
  CHECK(IsNewer("1.10.0", "1.9.9"));
  CHECK(IsNewer("2.0.0", "1.99.99"));
  CHECK_FALSE(IsNewer("1.0.0", "1.0.0"));
  CHECK_FALSE(IsNewer("1.0.0", "1.0.1"));
  for (const char* bad : {"", "2", "2.0", "2.0.0.0", "2.0.x", "2..0", " 2.0.0", "-2.0.0", "2.0.0-beta", "999999.0.0"}) CHECK_FALSE(IsNewer(bad, "1.0.0"));
}

TEST_CASE("updates: GitHub's answer") {
  std::string hash(64, 'a');
  auto answer = [&](std::string tag, std::string name, std::string digest, std::string size) {
    return R"({"tag_name":")" + tag + R"(","assets":[{"name":"HowlBrowserSetup.exe","digest":"sha256:)" + std::string(64, 'b') +
           R"(","size":9},{"name":")" + name + R"(","digest":)" + digest + R"(,"size":)" + size + "}]}";
  };
  std::string good = "\"sha256:" + hash + "\"";
  auto release = ParseRelease(answer("v1.2.3", "HowlBrowser.exe", good, "5"));
  REQUIRE(release);
  CHECK(release->version == "1.2.3");
  CHECK(release->sha256 == hash);
  CHECK(release->size == 5);
  CHECK_FALSE(ParseRelease(answer("1.2.3", "HowlBrowser.exe", good, "5")));
  CHECK_FALSE(ParseRelease(answer("v1.2.3/../../x", "HowlBrowser.exe", good, "5")));
  CHECK_FALSE(ParseRelease(answer("v1.2.3", "Other.exe", good, "5")));
  CHECK_FALSE(ParseRelease(answer("v1.2.3", "HowlBrowser.exe", "null", "5")));  // no checksum, no update
  CHECK_FALSE(ParseRelease(answer("v1.2.3", "HowlBrowser.exe", "\"sha256:abc\"", "5")));
  CHECK_FALSE(ParseRelease(answer("v1.2.3", "HowlBrowser.exe", "\"md5:" + hash + "\"", "5")));
  CHECK_FALSE(ParseRelease(answer("v1.2.3", "HowlBrowser.exe", good, "\"5\"")));
  for (const char* bad : {"", "[]", "null", "<html>", R"({"message":"rate limit"})", R"({"tag_name":5,"assets":[]})", R"({"tag_name":"v1.0.0","assets":[5]})"})
    CHECK_FALSE(ParseRelease(bad));
}

TEST_CASE("updates: only the described program is accepted") {
  // sha256("MZabc")
  Release release{"1.2.3", "", 5};
  std::string program = "MZabc";
  CHECK_FALSE(Matches(program, release));
  release.sha256 = "b3c33302a88a0806b0ab0ba3be9dc102e6026a7bb82e11d1811c873d8aa64219";
  CHECK(Matches(program, release));
  CHECK_FALSE(Matches("MZabd", release));
  CHECK_FALSE(Matches("MZabcd", release));
  CHECK_FALSE(Matches("", release));
}
