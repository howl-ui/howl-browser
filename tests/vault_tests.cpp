#include <doctest.h>
#include <windows.h>

#include <dbghelp.h>
#include <sodium.h>

#include <filesystem>
#include <fstream>
#include <set>

#include "core/login_file.h"
#include "core/passwords.h"
#include "core/text.h"
#include "core/vault.h"

using namespace howl;
namespace fs = std::filesystem;

static std::string ReadFile(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  REQUIRE(in);
  return {(std::istreambuf_iterator<char>(in)), {}};
}
static void WriteFile(const fs::path& path, std::string_view data) {
  std::ofstream(path, std::ios::binary | std::ios::trunc).write(data.data(), (std::streamsize)data.size());
}
static const PublicSuffixes& Suffixes() {
  static auto* s = [] {
    auto* p = new PublicSuffixes;
    p->Load(ReadFile(fs::path(LISTS_DIR) / "public_suffix_list.dat"));
    return p;
  }();
  return *s;
}

struct VaultDir {
  fs::path path = fs::temp_directory_path() / ("howl-vault-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(next++));
  fs::path file = path / L"vault.db";
  static inline int next = 0;
  VaultDir() { fs::create_directories(path); }
  ~VaultDir() {
    std::error_code ec;
    fs::remove_all(path, ec);
  }
};
static SecureBytes S(std::string_view s) { return SecureBytes::Copy(s); }
static std::string V(const SecureBytes& s) { return std::string(s.view()); }
static LoginChange New(const char* url, const char* user, const char* password) {
  LoginChange c;
  c.fields = {url, "title of " + std::string(user), user};
  c.password = S(password);
  c.notes = S("note");
  return c;
}
static std::string AddOne(Vault& v, LoginChange c) {
  std::vector<LoginChange> all;
  all.push_back(std::move(c));
  return v.Apply(std::move(all)).at(0);
}
// Key derivation at the floor takes a tenth of a second, so tests share these.
static const KdfParams& Params() {
  static KdfParams p = KdfParams::Floor();
  return p;
}
static const SecretKey& Key() {
  static SecretKey k = DeriveKey(S("correct horse"), Params());
  return k;
}
static const SecretKey& WrongKey() {
  static SecretKey k = DeriveKey(S("Correct horse"), Params());
  return k;
}
template <class F>
static std::optional<VaultProblem> Problem(F&& f) {
  try {
    f();
  } catch (const VaultError& e) {
    return e.problem;
  }
  return std::nullopt;
}
static std::string Column(const fs::path& file, const char* sql) {
  Database db(Narrow(file.wstring()));
  auto q = db.Query(sql);
  REQUIRE(q.Step());
  return q.Blob(0);
}

TEST_CASE("vault: round trip") {
  VaultDir dir;
  std::string a, b;
  {
    Vault v(dir.file);
    CHECK_FALSE(v.exists());
    v.Create(Params(), Key());
    CHECK(v.unlocked());
    a = AddOne(v, New("https://a.test/login", "ann", "pw-one"));
    auto c = New("https://b.test", "bob", "pw-two");
    c.fields.siblings = true;
    b = AddOne(v, std::move(c));
    v.Lock();
    CHECK_FALSE(v.unlocked());
    CHECK(v.logins().empty());
    CHECK(Problem([&] { v.Password(a); }) == VaultProblem::Locked);
    CHECK(Problem([&] { v.Remove(a); }) == VaultProblem::Locked);
  }
  Vault v(dir.file);
  REQUIRE(v.exists());
  v.Unlock(Key());
  REQUIRE(v.logins().size() == 2);
  CHECK(v.damaged() == 0);
  CHECK(v.Find(a)->origin == "https://a.test");
  CHECK(v.Find(a)->username == "ann");
  CHECK(v.Find(b)->siblings);
  CHECK(V(v.Password(a)) == "pw-one");
  CHECK(V(v.Notes(a)) == "note");

  LoginChange edit;
  edit.id = a;
  edit.fields = *v.Find(a);
  edit.fields.username = "anna";
  AddOne(v, std::move(edit));
  CHECK(V(v.Password(a)) == "pw-one");  // untouched secrets stay
  v.Used(a, 12345);
  CHECK(v.Find(a)->used == 12345);
  v.Remove(b);
  v.Lock();
  v.Unlock(Key());
  CHECK(v.logins().size() == 1);
  CHECK(v.damaged() == 0);
  CHECK(v.Find(a)->username == "anna");
}

TEST_CASE("vault: the file reveals nothing about entries") {
  VaultDir dir;
  Vault v(dir.file);
  v.Create(Params(), Key());
  std::string id = AddOne(v, New("https://needle-site.test", "needle-user", "needle-password"));
  std::string file = ReadFile(dir.file);
  CHECK(file.find("needle") == file.npos);
  CHECK(file.find("title of") == file.npos);
  size_t before = Column(dir.file, "SELECT data FROM entry").size();
  LoginChange edit;
  edit.id = id;
  edit.fields = *v.Find(id);
  edit.password = S("needle-password-that-is-longer");
  std::string nonce = Column(dir.file, "SELECT nonce FROM entry");
  AddOne(v, std::move(edit));
  CHECK(Column(dir.file, "SELECT data FROM entry").size() == before);  // padding hides the length
  CHECK(Column(dir.file, "SELECT nonce FROM entry") != nonce);
}

TEST_CASE("vault: wrong password") {
  VaultDir dir;
  Vault v(dir.file);
  v.Create(Params(), Key());
  v.Lock();
  CHECK(Problem([&] { v.Unlock(WrongKey()); }) == VaultProblem::WrongPassword);
  CHECK_FALSE(v.unlocked());
  CHECK(Problem([&] { v.Verify(WrongKey()); }) == VaultProblem::WrongPassword);
  v.Unlock(Key());
}

TEST_CASE("vault: every flipped byte in the header or an entry is noticed") {
  VaultDir dir;
  {
    Vault v(dir.file);
    v.Create(Params(), Key());
    AddOne(v, New("https://a.test", "ann", "pw-one"));
    AddOne(v, New("https://b.test", "bob", "pw-two"));
  }
  struct Case {
    const char *table, *column;
    bool opens;  // the vault still opens, but read-only
  };
  for (Case c : {Case{"header", "vault_id", false}, {"header", "salt", false}, {"header", "nonce", false},
                 {"header", "wrapped_key", false}, {"header", "manifest", true}, {"entry", "nonce", true},
                 {"entry", "data", true}}) {
    std::string column = c.column, table = c.table;
    std::string original = Column(dir.file, ("SELECT " + column + " FROM " + table).c_str());
    size_t step = original.size() > 64 ? 17 : 5;
    for (size_t i = 0; i < original.size(); i += step) {
      CAPTURE(column);
      CAPTURE(i);
      std::string changed = original;
      changed[i] ^= 0x01;
      auto store = [&](const std::string& from, const std::string& to) {
        Database db(Narrow(dir.file.wstring()));
        db.Run("UPDATE " + table + " SET " + column + " = ?1 WHERE " + column + " = ?2", Statement::BlobView{to},
               Statement::BlobView{from});
        REQUIRE(db.Changes() == 1);
      };
      store(original, changed);
      {
        Vault v(dir.file);
        // The salt changes what the password derives to, so derive again as the browser would.
        SecretKey wrap = column == "salt" && i == 0 ? DeriveKey(S("correct horse"), v.Params()) : SecretKey();
        const SecretKey& key = column == "salt" && i == 0 ? wrap : Key();
        if (c.opens) {
          v.Unlock(key);
          CHECK(v.damaged() >= 1);
          CHECK(Problem([&] { AddOne(v, New("https://c.test", "c", "c")); }) == VaultProblem::ReadOnly);
          CHECK(v.logins().size() == (table == "entry" ? 1 : 2));  // the healthy ones can still be read
        } else {
          CHECK(Problem([&] { v.Unlock(key); }) == VaultProblem::WrongPassword);
        }
      }
      store(changed, original);
    }
  }
  Vault v(dir.file);
  v.Unlock(Key());
  CHECK(v.damaged() == 0);
}

TEST_CASE("vault: swapped, removed and replayed records") {
  VaultDir dir;
  std::string a, b;
  {
    Vault v(dir.file);
    v.Create(Params(), Key());
    a = AddOne(v, New("https://a.test", "ann", "pw-one"));
    b = AddOne(v, New("https://b.test", "bob", "pw-two"));
  }
  std::string good = ReadFile(dir.file);
  auto tamper = [&](const char* sql) {
    WriteFile(dir.file, good);
    Database(Narrow(dir.file.wstring())).Exec(sql);
  };
  tamper("CREATE TEMP TABLE t AS SELECT * FROM entry;"
         "UPDATE entry SET (nonce, data) = (SELECT nonce, data FROM t WHERE t.id <> entry.id);");
  {
    Vault v(dir.file);
    v.Unlock(Key());
    CHECK(v.damaged() == 2);
    CHECK(v.logins().empty());
  }
  tamper("DELETE FROM entry WHERE id = (SELECT min(id) FROM entry)");
  {
    Vault v(dir.file);
    v.Unlock(Key());
    CHECK(v.damaged() == 1);
  }
  // An old version of one record, put back after the password in it was changed.
  WriteFile(dir.file, good);
  std::string old_nonce, old_data;
  {
    Database db(Narrow(dir.file.wstring()));
    auto q = db.Query("SELECT nonce, data FROM entry WHERE hex(id) = upper(?1)");
    q.Bind(a);
    REQUIRE(q.Step());
    old_nonce = q.Blob(0);
    old_data = q.Blob(1);
  }
  {
    Vault v(dir.file);
    v.Unlock(Key());
    LoginChange edit;
    edit.id = a;
    edit.fields = *v.Find(a);
    edit.password = S("pw-new");
    AddOne(v, std::move(edit));
  }
  Database(Narrow(dir.file.wstring()))
      .Run("UPDATE entry SET nonce = ?1, data = ?2 WHERE hex(id) = upper(?3)", Statement::BlobView{old_nonce},
           Statement::BlobView{old_data}, a);
  Vault v(dir.file);
  v.Unlock(Key());
  CHECK(v.damaged() == 1);

  // A record from another vault with the same password.
  VaultDir other;
  Vault w(other.file);
  w.Create(Params(), Key());
  AddOne(w, New("https://c.test", "cat", "pw-three"));
  w.Lock();
  Database db(Narrow(other.file.wstring()));
  db.Run("INSERT INTO entry VALUES(unhex(?1), ?2, ?3)", a, Statement::BlobView{old_nonce}, Statement::BlobView{old_data});
  w.Unlock(Key());
  CHECK(w.damaged() == 1);
  CHECK(w.logins().size() == 1);
}

TEST_CASE("vault: truncated and foreign files") {
  VaultDir dir;
  {
    Vault v(dir.file);
    v.Create(Params(), Key());
    for (int i = 0; i < 60; i++) AddOne(v, New("https://a.test", ("user" + std::to_string(i)).c_str(), "pw"));
  }
  std::string good = ReadFile(dir.file);
  for (size_t size : {good.size() - 1, good.size() - 4096, good.size() / 2, (size_t)5000, (size_t)4096, (size_t)100, (size_t)10}) {
    CAPTURE(size);
    WriteFile(dir.file, std::string_view(good).substr(0, size));
    Vault v(dir.file);
    auto problem = Problem([&] { v.Unlock(Key()); });
    bool noticed = problem == VaultProblem::Damaged || (!problem && v.damaged() > 0);
    CHECK(noticed);
  }
  WriteFile(dir.file, std::string(20000, 'x'));
  Vault v(dir.file);
  CHECK(Problem([&] { v.Params(); }) == VaultProblem::Damaged);
}

TEST_CASE("vault: weakened, absurd and unknown key derivation settings are refused") {
  VaultDir dir;
  {
    Vault v(dir.file);
    v.Create(Params(), Key());
  }
  std::string good = ReadFile(dir.file);
  for (const char* change : {"ops = 1", "ops = 2", "ops = 0", "ops = -1", "ops = 33", "ops = 9223372036854775807",
                             "memory = 67108863", "memory = 0", "memory = -1", "memory = 1073741825",
                             "memory = 9223372036854775807", "kdf = 'argon2i13'", "kdf = 'none'"}) {
    CAPTURE(change);
    WriteFile(dir.file, good);
    Database(Narrow(dir.file.wstring())).Exec((std::string("UPDATE header SET ") + change).c_str());
    Vault v(dir.file);
    CHECK(Problem([&] { v.Params(); }) == VaultProblem::UnsafeHeader);
    CHECK(Problem([&] { v.Unlock(Key()); }) == VaultProblem::UnsafeHeader);
  }
  // Inside the limits, but not what the vault was made with: the header is bound to the key.
  WriteFile(dir.file, good);
  Database(Narrow(dir.file.wstring())).Exec("UPDATE header SET ops = 4");
  Vault v(dir.file);
  CHECK(Problem([&] { v.Unlock(Key()); }) == VaultProblem::WrongPassword);
}

TEST_CASE("vault: an interrupted write leaves the old state") {
  VaultDir dir, copy;
  std::string id;
  {
    Vault v(dir.file);
    v.Create(Params(), Key());
    for (int i = 0; i < 40; i++) id = AddOne(v, New("https://a.test", "ann", "pw-old"));
  }
  {
    // Forces half-done changes into the file, then copies file and journal as a power cut would
    // leave them.
    Database db(Narrow(dir.file.wstring()));
    db.Exec("PRAGMA cache_size = 1; PRAGMA cache_spill = 1; BEGIN IMMEDIATE;"
            "UPDATE entry SET data = zeroblob(length(data)); UPDATE header SET wrapped_key = zeroblob(48);");
    fs::path journal = dir.file;
    journal += L"-journal";
    REQUIRE(fs::exists(journal));
    fs::copy_file(dir.file, copy.file);
    fs::path to = copy.file;
    to += L"-journal";
    fs::copy_file(journal, to);
    CHECK(ReadFile(copy.file) != ReadFile(journal));
    db.Exec("ROLLBACK");
  }
  Vault v(copy.file);
  v.Unlock(Key());
  CHECK(v.damaged() == 0);
  CHECK(v.logins().size() == 40);
  CHECK(V(v.Password(id)) == "pw-old");
}

TEST_CASE("vault: a failed batch changes nothing") {
  VaultDir dir;
  Vault v(dir.file);
  v.Create(Params(), Key());
  std::vector<LoginChange> batch;
  batch.push_back(New("https://a.test", "ann", "one"));
  batch.push_back(New("https://b.test", "bob", "two"));
  batch.back().id = std::string(32, '0');  // no such entry
  CHECK_THROWS(v.Apply(std::move(batch)));
  CHECK(v.logins().empty());
  v.Lock();
  v.Unlock(Key());
  CHECK(v.logins().empty());
  CHECK(v.damaged() == 0);
}

TEST_CASE("vault: changing the password and rotating the key") {
  VaultDir dir;
  Vault v(dir.file);
  v.Create(Params(), Key());
  std::string id = AddOne(v, New("https://a.test", "ann", "pw"));
  std::string data = Column(dir.file, "SELECT data FROM entry");
  KdfParams params = KdfParams::Floor();
  SecretKey next = DeriveKey(S("battery staple"), params);
  CHECK(Problem([&] { v.ChangePassword(WrongKey(), params, next); }) == VaultProblem::WrongPassword);
  v.ChangePassword(Key(), params, next);
  CHECK(Column(dir.file, "SELECT data FROM entry") == data);  // only the wrap changed
  v.Lock();
  CHECK(Problem([&] { v.Unlock(Key()); }) == VaultProblem::WrongPassword);
  v.Unlock(next);

  Vault::HelloWrap hello;
  RandomBytes(hello.challenge.data(), hello.challenge.size());
  v.EnableHello(hello, WrongKey());
  CHECK(Problem([&] { v.Rotate(Key()); }) == VaultProblem::WrongPassword);
  v.Rotate(next);
  CHECK(Column(dir.file, "SELECT data FROM entry") != data);
  CHECK_FALSE(v.Hello());
  CHECK(V(v.Password(id)) == "pw");
  v.Lock();
  v.Unlock(next);
  CHECK(v.damaged() == 0);
  CHECK(V(v.Password(id)) == "pw");
}

TEST_CASE("vault: the Hello wrap") {
  VaultDir dir;
  Vault v(dir.file);
  v.Create(Params(), Key());
  AddOne(v, New("https://a.test", "ann", "pw"));
  CHECK_FALSE(v.Hello());
  Vault::HelloWrap hello;
  RandomBytes(hello.challenge.data(), hello.challenge.size());
  SecretKey secret = SecretKey::Random();
  v.EnableHello(hello, secret);
  v.Lock();
  REQUIRE(v.Hello());
  CHECK(v.Hello()->challenge == hello.challenge);
  CHECK(Problem([&] { v.UnlockWithHello(SecretKey::Random()); }) == VaultProblem::WrongPassword);
  v.UnlockWithHello(secret);
  CHECK(v.logins().size() == 1);
  v.Lock();
  v.Unlock(Key());  // the master password keeps working
  v.DisableHello();
  v.Lock();
  CHECK_FALSE(v.Hello());
  CHECK(Problem([&] { v.UnlockWithHello(secret); }) == VaultProblem::WrongPassword);
}

TEST_CASE("vault: migrations make a backup and are all or nothing") {
  VaultDir dir;
  std::string name = Narrow(dir.file.wstring());
  Database db(name);
  db.Exec("CREATE TABLE t(x); INSERT INTO t VALUES(1); PRAGMA user_version = 1;");
  std::vector<std::function<void(Database&)>> steps = {
      nullptr, [](Database& d) { d.Exec("UPDATE t SET x = 2"); }, [](Database&) { throw std::runtime_error("no"); }};
  CHECK_THROWS(MigrateDatabase(db, dir.file, 3, steps));
  auto value = [](Database& d) {
    auto q = d.Query("SELECT x, (SELECT user_version FROM pragma_user_version) FROM t");
    REQUIRE(q.Step());
    return std::pair(q.Int(0), q.Int(1));
  };
  CHECK(value(db) == std::pair<int64_t, int64_t>(1, 1));
  MigrateDatabase(db, dir.file, 2, steps);
  CHECK(value(db) == std::pair<int64_t, int64_t>(2, 2));
  Database backup(name + ".v1.bak");
  CHECK(value(backup) == std::pair<int64_t, int64_t>(1, 1));
  CHECK(Problem([&] { MigrateDatabase(db, dir.file, 1, steps); }) == VaultProblem::Newer);
}

TEST_CASE("vault: reused and weak passwords are flagged") {
  VaultDir dir;
  Vault v(dir.file);
  v.Create(Params(), Key());
  auto a = AddOne(v, New("https://a.test", "a", "tr0ub4dor&3-Xy"));
  auto b = AddOne(v, New("https://b.test", "b", "tr0ub4dor&3-Xy"));
  auto c = AddOne(v, New("https://c.test", "c", "Password2024!"));
  CHECK(v.Find(a)->reused);
  CHECK(v.Find(b)->reused);
  CHECK_FALSE(v.Find(a)->weak);
  CHECK_FALSE(v.Find(c)->reused);
  CHECK(v.Find(c)->weak);
  v.Remove(b);
  CHECK_FALSE(v.Find(a)->reused);
}

TEST_CASE("key derivation: calibration respects the floor and the ceiling") {
  KdfParams p = KdfParams::Calibrate(150);
  CHECK_NOTHROW(p.Check());
  CHECK(p.salt != KdfParams::Floor().salt);
}

TEST_CASE("origins: which login belongs to which page") {
  auto& s = Suffixes();
  auto match = [&](const char* login, const char* page, bool siblings = false) {
    return LoginMatches(LoginOrigin(login, s), siblings, LoginOrigin(page, s), s);
  };
  CHECK(match("https://example.com/login", "https://example.com/other?x"));
  CHECK(match("example.com", "https://EXAMPLE.com:443/"));
  for (bool siblings : {false, true}) {
    CAPTURE(siblings);
    CHECK_FALSE(match("https://example.com", "https://example.com.evil.com", siblings));
    CHECK_FALSE(match("https://example.com", "https://evil-example.com", siblings));
    CHECK_FALSE(match("https://example.com", "https://example.co", siblings));
    CHECK_FALSE(match("https://example.com", "https://ex\xD0\xB0mple.com", siblings));  // Cyrillic a
    CHECK_FALSE(match("https://example.com", "https://xn--exmple-4nf.com", siblings));
    CHECK_FALSE(match("https://example.com", "https://example.com:8443", siblings));
    CHECK_FALSE(match("https://example.com", "http://example.com", siblings));
    CHECK_FALSE(match("http://example.com", "https://example.com", siblings));
    CHECK_FALSE(match("https://example.com", "https://example.com@evil.com", siblings));
    CHECK_FALSE(match("https://alice.github.io", "https://bob.github.io", siblings));
    CHECK_FALSE(match("https://github.io", "https://bob.github.io", siblings));
    CHECK_FALSE(match("https://shop.co.uk", "https://bank.co.uk", siblings));
    CHECK_FALSE(match("https://co.uk", "https://bank.co.uk", siblings));
    CHECK_FALSE(match("http://10.0.0.1", "http://10.0.0.2", siblings));
    CHECK_FALSE(match("http://a.intranet/", "http://b.intranet/", siblings));
    CHECK_FALSE(match("https://example.com", "", siblings));
    CHECK_FALSE(match("", "", siblings));
  }
  CHECK_FALSE(match("https://login.example.com", "https://www.example.com"));
  CHECK(match("https://login.example.com", "https://www.example.com", true));
  CHECK(match("https://a.shop.co.uk", "https://shop.co.uk", true));
  CHECK_FALSE(match("https://login.example.com", "https://www.example.com:8443", true));
  CHECK(LoginOrigin("https://m\xC3\xBCnchen.de/x", s) == "https://xn--mnchen-3ya.de");
  CHECK(LoginOrigin("https://M\xC3\xBCnchen.de:8443", s) == "https://xn--mnchen-3ya.de:8443");
  for (const char* bad : {"", "two words", "javascript:alert(1)", "file:///C:/x", "android://key@com.app/", "about:blank"})
    CHECK(LoginOrigin(bad, s).empty());
}

TEST_CASE("generator") {
  GeneratorOptions o;
  std::set<std::string> seen;
  for (int i = 0; i < 300; i++) {
    std::string p = V(GeneratePassword(o));
    CHECK(p.size() == 20);
    CHECK_FALSE(IsWeakPassword(p));
    CHECK(seen.insert(p).second);
  }
  o.length = 8;
  for (int i = 0; i < 300; i++) {
    std::string p = V(GeneratePassword(o));
    int kinds = 0;
    for (std::string_view c : {"abcdefghijklmnopqrstuvwxyz", "ABCDEFGHIJKLMNOPQRSTUVWXYZ", "0123456789", "!#$%&()*+,-./:;<=>?@[]^_{|}~"})
      kinds += p.find_first_of(c) != p.npos;
    CHECK(kinds == 4);
  }
  // 200,000 digits: each should turn up about 20,000 times. Five sigma is about 670.
  o = {.length = 100, .lower = false, .upper = false, .digits = true, .symbols = false};
  int count[10] = {};
  for (int i = 0; i < 2000; i++)
    for (char c : V(GeneratePassword(o))) count[c - '0']++;
  for (int c : count) CHECK(std::abs(c - 20000) < 700);
  o.digits = false;
  CHECK_THROWS(GeneratePassword(o));
  o.digits = true;
  o.length = 7;
  CHECK_THROWS(GeneratePassword(o));
  o.length = 129;
  CHECK_THROWS(GeneratePassword(o));

  std::string words = ReadFile(fs::path(LISTS_DIR) / "eff_large_wordlist.txt");
  for (int n : {4, 6, 12}) {
    std::string p = V(GeneratePassphrase(n, words));
    CHECK(std::count(p.begin(), p.end(), '-') >= n - 1);  // a few words contain a hyphen
  }
  CHECK_THROWS(GeneratePassphrase(3, words));
  CHECK_THROWS(GeneratePassphrase(6, "11111\tabacus\n"));
}

TEST_CASE("breach check: only the prefix, and padding is ignored") {
  BreachQuery q("password");  // SHA-1 5BAA6 1E4C9B93F3F0682250B6CF8331B7EE68FD8
  CHECK(std::string(q.prefix) == "5BAA6");
  CHECK(BreachCount("003D68EB55068C33ACE09247EE4C639306B:3\r\n1E4C9B93F3F0682250B6CF8331B7EE68FD8:9545824\r\n", q) == 9545824);
  CHECK(BreachCount("1E4C9B93F3F0682250B6CF8331B7EE68FD8:0\r\n", q) == 0);
  CHECK(BreachCount("", q) == 0);
  CHECK(BreachCount("<html>1E4C9B93F3F0682250B6CF8331B7EE68FD8", q) == 0);
}

TEST_CASE("import: Chrome, Edge, Firefox, and awkward fields") {
  auto& s = Suffixes();
  auto rows = ParseLoginCsv(S("\xEF\xBB\xBFname,url,username,password,note\r\n"
                              "A,https://a.test/login,ann,\"p\"\"w,1\",\"two\r\nlines\"\r\n"
                              "<img src=x>,https://b.test,\"=cmd()\",plain,\r\n"
                              "App,android://k@com.app/,x,y,\r\n"
                              "NoPassword,https://c.test,x,,\r\n"
                              "Short,https://d.test\r\n"),
                            s);
  REQUIRE(rows.size() == 5);
  CHECK(V(*rows[0].change.password) == "p\"w,1");
  CHECK(V(*rows[0].change.notes) == "two\r\nlines");
  CHECK(rows[1].change.fields.title == "<img src=x>");
  CHECK(rows[1].change.fields.username == "=cmd()");
  for (int i : {2, 3, 4}) CHECK(rows[i].kind == ImportRow::Kind::Invalid);

  auto fox = ParseLoginCsv(S("\"url\",\"username\",\"password\",\"httpRealm\",\"formActionOrigin\",\"guid\",\"timeCreated\","
                             "\"timeLastUsed\",\"timePasswordChanged\"\n"
                             "\"https://a.test\",\"ann\",\"pw\",,\"https://a.test\",\"{1}\",\"1700000000000\",\"1700000000001\",\"1700000000002\"\n"),
                           s);
  REQUIRE(fox.size() == 1);
  CHECK(fox[0].change.created == 1700000000000);
  CHECK(fox[0].change.modified == 1700000000002);
  CHECK(fox[0].change.fields.title == "a.test");

  CHECK_THROWS(ParseLoginCsv(S("hello\nworld"), s));
  CHECK_THROWS(ParseLoginCsv(S(""), s));
  CHECK_THROWS(ParseLoginCsv(S("url,username,password\n\"https://a.test,ann"), s));
}

TEST_CASE("import: duplicates and conflicts; export and back") {
  VaultDir dir;
  Vault v(dir.file);
  v.Create(Params(), Key());
  AddOne(v, New("https://a.test", "ann", "same"));
  auto b = AddOne(v, New("https://b.test", "bob", "old, \"quoted\"\nand more"));
  auto rows = ParseLoginCsv(S("url,username,password\nhttps://a.test/x,ann,same\nhttps://b.test,bob,new\n"
                              "https://c.test,cat,c\nhttps://c.test,cat,c\nhttps://a.test,other,same\n"),
                            Suffixes());
  JudgeImport(rows, v);
  using K = ImportRow::Kind;
  CHECK(rows[0].kind == K::Duplicate);
  CHECK(rows[1].kind == K::Conflict);
  CHECK(rows[1].existing == b);
  CHECK(rows[2].kind == K::New);
  CHECK(rows[3].kind == K::Duplicate);
  CHECK(rows[4].kind == K::New);

  std::string sealed = SealExport(WriteLoginCsv(v), Params(), Key());
  CHECK(IsExport(sealed));
  CHECK(sealed.find("bob") == sealed.npos);
  CHECK(ExportParams(sealed).salt == Params().salt);
  auto back = ParseLoginCsv(OpenExport(sealed, Key()), Suffixes());
  JudgeImport(back, v);
  REQUIRE(back.size() == 2);
  for (auto& r : back) CHECK(r.kind == K::Duplicate);
  CHECK(Problem([&] { OpenExport(sealed, WrongKey()); }) == VaultProblem::WrongPassword);
  for (size_t i : {(size_t)16, (size_t)33, (size_t)50, (size_t)80, sealed.size() - 1}) {
    std::string bad = sealed;
    bad[i] ^= 1;
    CHECK(Problem([&] { OpenExport(bad, Key()); }));
  }
  CHECK(Problem([&] { OpenExport(sealed.substr(0, sealed.size() - 5), Key()); }) == VaultProblem::WrongPassword);
  CHECK(Problem([&] { OpenExport(sealed.substr(0, 60), Key()); }) == VaultProblem::Damaged);
}

// ---- What stays behind in memory

static std::string FullDump(const fs::path& path) {
  HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
  REQUIRE(file != INVALID_HANDLE_VALUE);
  BOOL ok = MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), file, MiniDumpWithFullMemory, nullptr, nullptr, nullptr);
  CloseHandle(file);
  REQUIRE(ok);
  return ReadFile(path);
}

TEST_CASE("memory: a full dump holds no keys while unlocked, and no passwords after use") {
  VaultDir dir;
  // The canaries exist in ordinary memory only in this scrambled form.
  auto canary = [](unsigned char seed) {
    SecureBytes out(24);
    for (size_t i = 0; i < out.size(); i++) out.data()[i] = (unsigned char)('a' + (seed * (i + 3) + i * i * 7) % 26);
    return out;
  };
  SecureBytes master = canary(5), password = canary(11);
  KdfParams params = KdfParams::Floor();
  SecretKey wrap = DeriveKey(master, params);
  Vault v(dir.file);
  v.Create(params, wrap);
  LoginChange c;
  c.fields = {"https://a.test", "a", "ann"};
  c.password = password.Clone();
  std::vector<LoginChange> all;
  all.push_back(std::move(c));
  std::string id = v.Apply(std::move(all)).at(0);
  CHECK(v.Password(id).Equals(password));
  WriteLoginCsv(v);
  v.Rotate(wrap);
  v.Lock();
  v.Unlock(wrap);
  unsigned char expected[32];
  {
    SecretKey::Access access(wrap);
    for (int i = 0; i < 32; i++) expected[i] = access.data()[i] ^ 0x5A;
  }
  // Kept scrambled too, so that the search does not find what it is searching with.
  std::string a = V(master), b = V(password);
  for (std::string* s : {&a, &b})
    for (char& ch : *s) ch ^= 0x5A;
  master = {};
  password = {};
  std::string dump = FullDump(dir.path / L"full.dmp");
  auto contains = [&](std::string_view scrambled) {
    for (size_t i = 0; i + scrambled.size() <= dump.size(); i++) {
      size_t n = 0;
      while (n < scrambled.size() && (char)(dump[i + n] ^ 0x5A) == scrambled[n]) n++;
      if (n == scrambled.size()) return true;
    }
    return false;
  };
  CHECK(contains(std::string("\x32\x2e\x2e\x2a\x29\x60\x75\x75\x3b\x74\x2e\x3f\x29\x2e", 14)));  // "https://a.test": the search works
  CHECK_FALSE(contains({reinterpret_cast<char*>(expected), 32}));
  CHECK_FALSE(contains(b));
  CHECK_FALSE(contains(a));
}
