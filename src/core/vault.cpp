#include "core/vault.h"

#include <windows.h>

#include <sodium.h>

#include <algorithm>
#include <chrono>
#include <map>

#include "core/address.h"
#include "core/passwords.h"
#include "core/text.h"

namespace howl {

namespace fs = std::filesystem;

static constexpr size_t kIdSize = 16, kNonceSize = crypto_aead_xchacha20poly1305_ietf_NPUBBYTES,
                        kTagSize = crypto_aead_xchacha20poly1305_ietf_ABYTES, kPadding = 128;
static constexpr char kKdfName[] = "argon2id13";
static_assert(SecretKey::kSize == crypto_aead_xchacha20poly1305_ietf_KEYBYTES && SecretKey::kSize == crypto_kdf_KEYBYTES);

static const char kVaultSchema[] = R"sql(
CREATE TABLE header(
  id INTEGER PRIMARY KEY CHECK(id = 1), vault_id BLOB NOT NULL, kdf TEXT NOT NULL, ops INTEGER NOT NULL,
  memory INTEGER NOT NULL, salt BLOB NOT NULL, nonce BLOB NOT NULL, wrapped_key BLOB NOT NULL, manifest BLOB NOT NULL,
  hello_challenge BLOB, hello_nonce BLOB, hello_wrapped_key BLOB);
CREATE TABLE entry(id BLOB PRIMARY KEY, nonce BLOB NOT NULL, data BLOB NOT NULL) WITHOUT ROWID;
PRAGMA user_version = 1;
)sql";

// ---- Small pieces

static void PutInt(std::string& out, uint64_t v) {
  for (int i = 0; i < 8; i++) out += (char)(v >> (8 * i));
}
static std::string Nonce() {
  std::string nonce(kNonceSize, '\0');
  RandomBytes(nonce.data(), nonce.size());
  return nonce;
}
static const unsigned char* U(std::string_view s) { return reinterpret_cast<const unsigned char*>(s.data()); }

static std::string Seal(const SecretKey& key, std::string_view plain, std::string_view nonce, std::string_view bound) {
  std::string out(plain.size() + kTagSize, '\0');
  SecretKey::Access access(key);
  crypto_aead_xchacha20poly1305_ietf_encrypt(reinterpret_cast<unsigned char*>(out.data()), nullptr, U(plain), plain.size(),
                                             U(bound), bound.size(), nullptr, U(nonce), access.data());
  return out;
}
static bool Unseal(const SecretKey& key, std::string_view data, std::string_view nonce, std::string_view bound,
                   unsigned char* out) {
  if (nonce.size() != kNonceSize || data.size() < kTagSize) return false;
  SecretKey::Access access(key);
  return crypto_aead_xchacha20poly1305_ietf_decrypt(out, nullptr, nullptr, U(data), data.size(), U(bound), bound.size(),
                                                    U(nonce), access.data()) == 0;
}
// Separate keys for separate jobs, all from the vault key.
enum SubKey : uint64_t { kEntries = 1, kManifest = 2 };
static SecretKey Derive(const SecretKey& key, SubKey which) {
  SecretKey out;
  SecretKey::Access from(key), to(out);
  crypto_kdf_derive_from_key(to.data(), SecretKey::kSize, which, "PrspctV1", from.data());
  return out;
}
static std::string IdBytes(const std::string& hex) {
  std::string out(kIdSize, '\0');
  size_t size = 0;
  if (sodium_hex2bin(reinterpret_cast<unsigned char*>(out.data()), out.size(), hex.data(), hex.size(), nullptr, &size, nullptr) != 0 ||
      size != kIdSize)
    throw VaultError(VaultProblem::Damaged, "There is no such entry.");
  return out;
}

// ---- Key derivation

KdfParams KdfParams::Floor() {
  KdfParams p;
  RandomBytes(p.salt.data(), p.salt.size());
  return p;
}

void KdfParams::Check() const {
  if (ops < kMinOps || memory < kMinMemory)
    throw VaultError(VaultProblem::UnsafeHeader, "The file asks for weak key derivation. It may have been tampered with.");
  if (ops > kMaxOps || memory > kMaxMemory)
    throw VaultError(VaultProblem::UnsafeHeader, "The file asks for excessive key derivation. It may have been tampered with.");
}

SecretKey DeriveKey(const SecureBytes& password, const KdfParams& p) {
  p.Check();
  SecretKey key;
  SecretKey::Access access(key);
  static_assert(sizeof p.salt == crypto_pwhash_SALTBYTES);
  if (crypto_pwhash(access.data(), SecretKey::kSize, reinterpret_cast<const char*>(password.data()), password.size(),
                    p.salt.data(), (unsigned long long)p.ops, (size_t)p.memory, crypto_pwhash_ALG_ARGON2ID13) != 0)
    throw VaultError(VaultProblem::Memory, "There is not enough free memory to derive the key.");
  return key;
}

KdfParams KdfParams::Calibrate(int target_ms) {
  KdfParams p = Floor();
  auto measure = [&p] {
    auto start = std::chrono::steady_clock::now();
    DeriveKey(SecureBytes::Copy("calibration"), p);
    return (std::max)(1.0, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
  };
  MEMORYSTATUSEX status{sizeof status};
  GlobalMemoryStatusEx(&status);
  // Memory is what hurts an attacker's hardware, so it grows first, up to an eighth of the RAM.
  int64_t most = (std::min<int64_t>)(512ll << 20, (int64_t)(status.ullTotalPhys / 8));
  double ms = measure();
  while (ms * 2 <= target_ms && p.memory * 2 <= most) {
    p.memory *= 2;
    ms = measure();
  }
  p.ops = std::clamp((int64_t)(p.ops * target_ms / ms + 0.5), kMinOps, kMaxOps);
  return p;
}

// ---- Entries as bytes

// [1: layout] then fields: [1: tag][4: length][bytes], padded so the size says little about the
// password.
struct Vault::Plain {
  Login login;  // without id and flags
  SecureBytes password, notes;
};

namespace {
enum Tag : unsigned char { kUrl = 1, kTitle, kUsername, kPassword, kNotes, kCreated, kModified, kUsed, kSiblings };
constexpr unsigned char kLayout = 1;
}  // namespace

static SecureBytes Pack(const Login& l, std::string_view password, std::string_view notes) {
  std::string created, modified, used;
  PutInt(created, (uint64_t)l.created);
  PutInt(modified, (uint64_t)l.modified);
  PutInt(used, (uint64_t)l.used);
  std::string_view siblings = l.siblings ? "1" : "0";
  const std::pair<Tag, std::string_view> fields[] = {
      {kUrl, l.url},         {kTitle, l.title},       {kUsername, l.username}, {kPassword, password}, {kNotes, notes},
      {kCreated, created},   {kModified, modified},   {kUsed, used},           {kSiblings, siblings}};
  size_t size = 1;
  for (auto& [tag, value] : fields) size += 5 + value.size();
  if (size > 1u << 20) throw std::invalid_argument("The entry is too large.");
  SecureBytes out((size / kPadding + 1) * kPadding);
  unsigned char* p = out.data();
  *p++ = kLayout;
  for (auto& [tag, value] : fields) {
    *p++ = tag;
    for (int i = 0; i < 4; i++) *p++ = (unsigned char)(value.size() >> (8 * i));
    memcpy(p, value.data(), value.size());
    p += value.size();
  }
  size_t padded = 0;
  sodium_pad(&padded, out.data(), size, kPadding, out.size());
  return out;
}

// ---- Opening

static fs::path Backup(const fs::path& file, int64_t version) {
  fs::path out = file;
  out += L".v" + std::to_wstring(version) + L".bak";
  return out;
}

void MigrateDatabase(Database& db, const fs::path& file, int target,
                     const std::vector<std::function<void(Database&)>>& steps) {
  int64_t version = 0;
  {
    auto q = db.Query("PRAGMA user_version");
    if (q.Step()) version = q.Int(0);
  }
  if (version > target) throw VaultError(VaultProblem::Newer, "The vault was written by a newer version of Howl.");
  if (version == target) return;
  std::error_code ec;
  fs::path backup = Backup(file, version);
  fs::remove(backup, ec);
  db.Run("VACUUM INTO ?1", Narrow(backup.wstring()));
  Transaction t(db);
  for (int64_t v = version; v < target; v++) steps.at((size_t)v)(db);
  db.Exec(("PRAGMA user_version = " + std::to_string(target)).c_str());
  t.Commit();
}

struct Vault::Header {
  std::string vault_id, nonce, wrapped, manifest, hello_challenge, hello_nonce, hello_wrapped;
  KdfParams params;

  // Everything that decides how the key is unwrapped is authenticated along with it.
  std::string Bound() const {
    std::string out = "howl vault key";
    PutInt(out, kSchema);
    out += vault_id;
    out += kKdfName;
    PutInt(out, (uint64_t)params.ops);
    PutInt(out, (uint64_t)params.memory);
    out.append(reinterpret_cast<const char*>(params.salt.data()), params.salt.size());
    return out;
  }
  std::string HelloBound() const {
    std::string out = "howl hello key";
    PutInt(out, kSchema);
    return out + vault_id + hello_challenge;
  }
};

static std::string EntryBound(const std::string& vault_id, std::string_view id) {
  std::string out = "howl vault entry";
  PutInt(out, Vault::kSchema);
  return out + vault_id + std::string(id);
}

bool Vault::exists() const {
  std::error_code ec;
  return fs::exists(file_, ec) && fs::file_size(file_, ec) > 0;
}

Database& Vault::Db() {
  if (db_) return *db_;
  try {
    auto db = std::make_unique<Database>(Narrow(file_.wstring()));
    // FULL and a rollback journal: a finished write survives a power cut. The journal only ever
    // holds what the file holds, which is ciphertext.
    db->Exec("PRAGMA journal_mode = DELETE; PRAGMA synchronous = FULL; PRAGMA secure_delete = ON;"
             "PRAGMA trusted_schema = OFF; PRAGMA cell_size_check = ON;");
    int64_t version = 0;
    {
      auto q = db->Query("PRAGMA user_version");
      if (q.Step()) version = q.Int(0);
    }
    if (version != 0) {
      MigrateDatabase(*db, file_, kSchema, {});  // version 1 is the first, so there are no steps yet
      auto check = db->Query("PRAGMA quick_check(1)");
      if (!check.Step() || check.Text(0) != "ok") throw DatabaseError("quick_check");
    }
    db_ = std::move(db);
  } catch (const DatabaseError&) {
    throw VaultError(VaultProblem::Damaged, "The vault file is damaged or not a vault.");
  }
  return *db_;
}

Vault::Header Vault::ReadHeader() {
  Database& db = Db();
  Header h;
  try {
    auto q = db.Query(
        "SELECT vault_id, kdf, ops, memory, salt, nonce, wrapped_key, manifest, hello_challenge, hello_nonce, "
        "hello_wrapped_key FROM header WHERE id = 1");
    if (!q.Step()) throw DatabaseError("no header");
    h.vault_id = q.Blob(0);
    std::string kdf = q.Text(1), salt = q.Blob(4);
    h.params.ops = q.Int(2);
    h.params.memory = q.Int(3);
    h.nonce = q.Blob(5);
    h.wrapped = q.Blob(6);
    h.manifest = q.Blob(7);
    h.hello_challenge = q.Blob(8);
    h.hello_nonce = q.Blob(9);
    h.hello_wrapped = q.Blob(10);
    if (h.vault_id.size() != kIdSize || salt.size() != h.params.salt.size() || h.nonce.size() != kNonceSize ||
        h.wrapped.size() != SecretKey::kSize + kTagSize)
      throw DatabaseError("sizes");
    if (kdf != kKdfName) throw VaultError(VaultProblem::UnsafeHeader, "The vault asks for an unknown key derivation.");
    memcpy(h.params.salt.data(), salt.data(), salt.size());
  } catch (const DatabaseError&) {
    throw VaultError(VaultProblem::Damaged, "The vault file is damaged or not a vault.");
  }
  h.params.Check();
  return h;
}

KdfParams Vault::Params() { return ReadHeader().params; }

void Vault::Create(const KdfParams& params, const SecretKey& wrap) {
  if (exists()) throw VaultError(VaultProblem::Damaged, "There is a vault already.");
  params.Check();
  SecretKey key = SecretKey::Random();
  Header h;
  h.params = params;
  h.vault_id.resize(kIdSize);
  RandomBytes(h.vault_id.data(), kIdSize);
  h.nonce = Nonce();
  {
    SecretKey::Access access(key);
    h.wrapped = Seal(wrap, {reinterpret_cast<char*>(access.data()), SecretKey::kSize}, h.nonce, h.Bound());
  }
  Database& db = Db();
  Transaction t(db);
  db.Exec(kVaultSchema);
  using Blob = Statement::BlobView;
  db.Run("INSERT INTO header(id, vault_id, kdf, ops, memory, salt, nonce, wrapped_key, manifest) "
         "VALUES(1, ?1, ?2, ?3, ?4, ?5, ?6, ?7, x'')",
         Blob{h.vault_id}, kKdfName, params.ops, params.memory,
         Blob{{reinterpret_cast<const char*>(params.salt.data()), params.salt.size()}}, Blob{h.nonce}, Blob{h.wrapped});
  db.Run("UPDATE header SET manifest = ?1", Blob{Manifest(key)});
  t.Commit();
  Open(std::move(key));
}

SecretKey Vault::Unwrap(const Header& h, const SecretKey& wrap) {
  SecretKey key;
  SecretKey::Access access(key);
  if (!Unseal(wrap, h.wrapped, h.nonce, h.Bound(), access.data()))
    throw VaultError(VaultProblem::WrongPassword, "The master password is not right.");
  return key;
}

void Vault::Unlock(const SecretKey& wrap) { Open(Unwrap(ReadHeader(), wrap)); }
void Vault::Verify(const SecretKey& wrap) { Unwrap(ReadHeader(), wrap); }

void Vault::Open(SecretKey key) {
  key_ = std::move(key);
  fingerprint_key_ = SecretKey::Random();
  try {
    LoadIndex();
  } catch (...) {
    Lock();
    throw;
  }
}

void Vault::Lock() {
  key_.reset();  // wipes
  fingerprint_key_.reset();
  for (auto& l : logins_)
    for (std::string* s : {&l.url, &l.title, &l.username, &l.origin}) Wipe(*s);
  logins_.clear();
  logins_.shrink_to_fit();
  fingerprints_.clear();
  damaged_ = 0;
  db_.reset();
}

// ---- Reading

// Binds the set of entries together, so one that was removed, or put back in an older version, is
// noticed. (Replacing the whole file with an older copy cannot be.)
std::string Vault::Manifest(const SecretKey& key) {
  SecretKey mac = Derive(key, kManifest);
  SecretKey::Access access(mac);
  crypto_generichash_state state;
  crypto_generichash_init(&state, access.data(), SecretKey::kSize, 32);
  auto add = [&](std::string_view s) {
    std::string size;
    PutInt(size, s.size());
    crypto_generichash_update(&state, U(size), size.size());
    crypto_generichash_update(&state, U(s), s.size());
  };
  Database& db = Db();
  {
    auto q = db.Query("SELECT vault_id FROM header");
    if (q.Step()) add(q.Blob(0));
  }
  auto q = db.Query("SELECT id, nonce, data FROM entry ORDER BY id");
  while (q.Step())
    for (int i = 0; i < 3; i++) add(q.Blob(i));
  std::string out(32, '\0');
  crypto_generichash_final(&state, reinterpret_cast<unsigned char*>(out.data()), out.size());
  return out;
}

SecureBytes Vault::Decrypt(const SecretKey& key, const std::string& id, std::string_view nonce, std::string_view data) {
  std::string vault_id = ReadHeader().vault_id;
  if (data.size() < kTagSize + kPadding) throw VaultError(VaultProblem::Damaged, "The entry is damaged.");
  SecureBytes plain(data.size() - kTagSize);
  if (!Unseal(Derive(key, kEntries), data, nonce, EntryBound(vault_id, id), plain.data()))
    throw VaultError(VaultProblem::Damaged, "The entry is damaged.");
  size_t size = 0;
  if (sodium_unpad(&size, plain.data(), plain.size(), kPadding) != 0)
    throw VaultError(VaultProblem::Damaged, "The entry is damaged.");
  plain.Shrink(size);
  return plain;
}

Vault::Plain Vault::Read(const std::string& id) {
  if (!key_) throw VaultError(VaultProblem::Locked, "The vault is locked.");
  std::string raw = IdBytes(id), nonce, data;
  {
    auto q = Db().Query("SELECT nonce, data FROM entry WHERE id = ?1");
    q.Bind(Statement::BlobView{raw});
    if (!q.Step()) throw VaultError(VaultProblem::Damaged, "There is no such entry.");
    nonce = q.Blob(0);
    data = q.Blob(1);
  }
  SecureBytes bytes = Decrypt(*key_, raw, nonce, data);
  Plain out;
  std::string_view s = bytes.view();
  auto broken = [] { return VaultError(VaultProblem::Damaged, "The entry is damaged."); };
  if (s.empty() || (unsigned char)s[0] != kLayout) throw broken();
  s.remove_prefix(1);
  while (!s.empty()) {
    if (s.size() < 5) throw broken();
    size_t size = 0;
    for (int i = 0; i < 4; i++) size |= (size_t)(unsigned char)s[1 + i] << (8 * i);
    if (size > s.size() - 5) throw broken();
    std::string_view value = s.substr(5, size);
    auto number = [&] {
      uint64_t v = 0;
      for (size_t i = 0; i < 8 && i < value.size(); i++) v |= (uint64_t)(unsigned char)value[i] << (8 * i);
      return (int64_t)v;
    };
    switch ((Tag)s[0]) {
      case kUrl: out.login.url = value; break;
      case kTitle: out.login.title = value; break;
      case kUsername: out.login.username = value; break;
      case kPassword: out.password = SecureBytes::Copy(value); break;
      case kNotes: out.notes = SecureBytes::Copy(value); break;
      case kCreated: out.login.created = number(); break;
      case kModified: out.login.modified = number(); break;
      case kUsed: out.login.used = number(); break;
      case kSiblings: out.login.siblings = value == "1"; break;
      default: throw broken();
    }
    s.remove_prefix(5 + size);
  }
  return out;
}

void Vault::Index(const std::string& id, const Plain& plain) {
  Login l = plain.login;
  l.id = id;
  l.origin = OriginOf(l.url);
  l.weak = !plain.password.empty() && IsWeakPassword(plain.password.view());
  l.has_notes = !plain.notes.empty();
  std::array<unsigned char, 16> print{};
  if (!plain.password.empty()) {
    SecretKey::Access access(*fingerprint_key_);
    crypto_generichash(print.data(), print.size(), plain.password.data(), plain.password.size(), access.data(), SecretKey::kSize);
  }
  auto it = std::find_if(logins_.begin(), logins_.end(), [&](const Login& x) { return x.id == id; });
  if (it == logins_.end()) {
    logins_.push_back(std::move(l));
    fingerprints_.push_back(print);
  } else {
    fingerprints_[it - logins_.begin()] = print;
    *it = std::move(l);
  }
}

void Vault::MarkReused() {
  std::map<std::array<unsigned char, 16>, int> count;
  for (auto& f : fingerprints_) count[f]++;
  const std::array<unsigned char, 16> none{};
  for (size_t i = 0; i < logins_.size(); i++) logins_[i].reused = fingerprints_[i] != none && count[fingerprints_[i]] > 1;
}

void Vault::LoadIndex() {
  logins_.clear();
  fingerprints_.clear();
  damaged_ = 0;
  try {
    std::vector<std::string> ids;
    {
      auto q = Db().Query("SELECT id FROM entry");
      while (q.Step()) ids.push_back(q.Blob(0));
    }
    for (auto& raw : ids) {
      if (raw.size() != kIdSize) {
        damaged_++;
        continue;
      }
      std::string id = ToHex({U(raw), raw.size()});
      try {
        Index(id, Read(id));
      } catch (const VaultError&) {
        damaged_++;
      }
    }
    std::string stored = ReadHeader().manifest, wanted = Manifest(*key_);
    if ((stored.size() != wanted.size() || sodium_memcmp(stored.data(), wanted.data(), wanted.size()) != 0) && !damaged_)
      damaged_ = 1;
  } catch (const DatabaseError&) {
    throw VaultError(VaultProblem::Damaged, "The vault file is damaged or not a vault.");
  }
  MarkReused();
}

const Login* Vault::Find(const std::string& id) const {
  auto it = std::find_if(logins_.begin(), logins_.end(), [&](const Login& l) { return l.id == id; });
  return it == logins_.end() ? nullptr : &*it;
}
SecureBytes Vault::Password(const std::string& id) { return Read(id).password; }
SecureBytes Vault::Notes(const std::string& id) { return Read(id).notes; }

// ---- Writing

void Vault::RequireWritable() const {
  if (!key_) throw VaultError(VaultProblem::Locked, "The vault is locked.");
  if (damaged_)
    throw VaultError(VaultProblem::ReadOnly, "The vault has damaged or missing entries, so it can only be read and exported.");
}

void Vault::Write(const SecretKey& key, const std::string& id, const SecureBytes& plain) {
  std::string raw = IdBytes(id), nonce = Nonce();
  std::string data = Seal(Derive(key, kEntries), plain.view(), nonce, EntryBound(ReadHeader().vault_id, raw));
  using Blob = Statement::BlobView;
  Db().Run("INSERT OR REPLACE INTO entry(id, nonce, data) VALUES(?1, ?2, ?3)", Blob{raw}, Blob{nonce}, Blob{data});
}

std::vector<std::string> Vault::Apply(std::vector<LoginChange> changes) {
  RequireWritable();
  int64_t now = NowMs();
  std::vector<std::string> ids;
  std::vector<Plain> plains;
  Transaction t(Db());
  for (auto& c : changes) {
    Plain p;
    std::string id = c.id;
    if (id.empty()) {
      unsigned char raw[kIdSize];
      RandomBytes(raw, sizeof raw);
      id = ToHex(raw);
      p.login.created = p.login.modified = now;
    } else {
      p = Read(id);
      if (c.password) p.login.modified = now;
    }
    static_cast<LoginFields&>(p.login) = std::move(c.fields);
    if (c.password) p.password = std::move(*c.password);
    if (c.notes) p.notes = std::move(*c.notes);
    if (c.created) p.login.created = c.created;
    if (c.modified) p.login.modified = c.modified;
    if (c.used) p.login.used = c.used;
    Write(*key_, id, Pack(p.login, p.password.view(), p.notes.view()));
    ids.push_back(id);
    plains.push_back(std::move(p));
  }
  Db().Run("UPDATE header SET manifest = ?1", Statement::BlobView{Manifest(*key_)});
  t.Commit();
  for (size_t i = 0; i < ids.size(); i++) Index(ids[i], plains[i]);  // only what is really stored
  MarkReused();
  return ids;
}

void Vault::Remove(const std::string& id) {
  RequireWritable();
  std::string raw = IdBytes(id);
  Transaction t(Db());
  Db().Run("DELETE FROM entry WHERE id = ?1", Statement::BlobView{raw});
  Db().Run("UPDATE header SET manifest = ?1", Statement::BlobView{Manifest(*key_)});
  t.Commit();
  for (size_t i = 0; i < logins_.size(); i++) {
    if (logins_[i].id != id) continue;
    logins_.erase(logins_.begin() + i);
    fingerprints_.erase(fingerprints_.begin() + i);
    break;
  }
  MarkReused();
}

void Vault::Used(const std::string& id, int64_t time) {
  const Login* l = Find(id);
  if (!l || damaged_) return;
  LoginChange change;
  change.id = id;
  change.fields = *l;
  change.used = time;
  std::vector<LoginChange> changes;
  changes.push_back(std::move(change));
  Apply(std::move(changes));
}

// ---- Keys

void Vault::DropBackups() {
  // Copies from before a schema change still open with the old password or key.
  std::error_code ec;
  for (int v = 0; v < kSchema; v++) fs::remove(Backup(file_, v), ec);
}

static void StoreWrap(Database& db, const std::string& nonce, const std::string& wrapped, const KdfParams& params) {
  using Blob = Statement::BlobView;
  db.Run("UPDATE header SET ops = ?1, memory = ?2, salt = ?3, nonce = ?4, wrapped_key = ?5", params.ops, params.memory,
         Blob{{reinterpret_cast<const char*>(params.salt.data()), params.salt.size()}}, Blob{nonce}, Blob{wrapped});
}

void Vault::ChangePassword(const SecretKey& old_wrap, const KdfParams& params, const SecretKey& new_wrap) {
  params.Check();
  Header h = ReadHeader();
  SecretKey key = Unwrap(h, old_wrap);
  h.params = params;
  h.nonce = Nonce();
  {
    SecretKey::Access access(key);
    h.wrapped = Seal(new_wrap, {reinterpret_cast<char*>(access.data()), SecretKey::kSize}, h.nonce, h.Bound());
  }
  Transaction t(Db());
  StoreWrap(Db(), h.nonce, h.wrapped, params);
  t.Commit();
  DropBackups();
}

void Vault::Rotate(const SecretKey& wrap) {
  RequireWritable();
  Header h = ReadHeader();
  Unwrap(h, wrap);  // the password has to be the current one
  SecretKey fresh = SecretKey::Random();
  h.nonce = Nonce();
  {
    SecretKey::Access access(fresh);
    h.wrapped = Seal(wrap, {reinterpret_cast<char*>(access.data()), SecretKey::kSize}, h.nonce, h.Bound());
  }
  Transaction t(Db());
  for (auto& l : logins_) {
    Plain p = Read(l.id);
    Write(fresh, l.id, Pack(p.login, p.password.view(), p.notes.view()));
  }
  StoreWrap(Db(), h.nonce, h.wrapped, h.params);
  // Hello wrapped the old key. It has to be set up again.
  Db().Run("UPDATE header SET manifest = ?1, hello_challenge = NULL, hello_nonce = NULL, hello_wrapped_key = NULL",
           Statement::BlobView{Manifest(fresh)});
  t.Commit();
  key_ = std::move(fresh);
  DropBackups();
}

std::optional<Vault::HelloWrap> Vault::Hello() {
  Header h = ReadHeader();
  HelloWrap out;
  if (h.hello_challenge.size() != out.challenge.size() || h.hello_wrapped.empty()) return std::nullopt;
  memcpy(out.challenge.data(), h.hello_challenge.data(), out.challenge.size());
  return out;
}

void Vault::EnableHello(const HelloWrap& hello, const SecretKey& secret) {
  if (!key_) throw VaultError(VaultProblem::Locked, "The vault is locked.");
  Header h = ReadHeader();
  h.hello_challenge.assign(reinterpret_cast<const char*>(hello.challenge.data()), hello.challenge.size());
  h.hello_nonce = Nonce();
  SecretKey::Access access(*key_);
  h.hello_wrapped = Seal(secret, {reinterpret_cast<char*>(access.data()), SecretKey::kSize}, h.hello_nonce, h.HelloBound());
  using Blob = Statement::BlobView;
  Db().Run("UPDATE header SET hello_challenge = ?1, hello_nonce = ?2, hello_wrapped_key = ?3", Blob{h.hello_challenge},
           Blob{h.hello_nonce}, Blob{h.hello_wrapped});
}

void Vault::UnlockWithHello(const SecretKey& secret) {
  Header h = ReadHeader();
  SecretKey key;
  {
    SecretKey::Access access(key);
    if (h.hello_wrapped.size() != SecretKey::kSize + kTagSize ||
        !Unseal(secret, h.hello_wrapped, h.hello_nonce, h.HelloBound(), access.data()))
      throw VaultError(VaultProblem::WrongPassword, "Windows Hello could not open the vault. Use the master password.");
  }
  Open(std::move(key));
}

void Vault::DisableHello() {
  ReadHeader();
  Db().Run("UPDATE header SET hello_challenge = NULL, hello_nonce = NULL, hello_wrapped_key = NULL");
}

// ---- Export files

static constexpr std::string_view kExportMagic = "PROSPECT-EXPORT1";
static constexpr size_t kExportHeader = 16 + 8 + 8 + 16 + kNonceSize;

bool IsExport(std::string_view file) { return file.starts_with(kExportMagic); }

KdfParams ExportParams(std::string_view file) {
  if (!IsExport(file) || file.size() < kExportHeader + kTagSize)
    throw VaultError(VaultProblem::Damaged, "The file is damaged or not a Howl export.");
  auto number = [&](size_t at) {
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v |= (uint64_t)(unsigned char)file[at + i] << (8 * i);
    return (int64_t)v;
  };
  KdfParams p;
  p.ops = number(16);
  p.memory = number(24);
  memcpy(p.salt.data(), file.data() + 32, p.salt.size());
  p.Check();
  return p;
}

std::string SealExport(const SecureBytes& content, const KdfParams& p, const SecretKey& key) {
  std::string out(kExportMagic);
  PutInt(out, (uint64_t)p.ops);
  PutInt(out, (uint64_t)p.memory);
  out.append(reinterpret_cast<const char*>(p.salt.data()), p.salt.size());
  std::string bound = out, nonce = Nonce();
  return out + nonce + Seal(key, content.view(), nonce, bound);
}

SecureBytes OpenExport(std::string_view file, const SecretKey& key) {
  ExportParams(file);
  std::string_view bound = file.substr(0, 48), nonce = file.substr(48, kNonceSize), data = file.substr(kExportHeader);
  SecureBytes out(data.size() - kTagSize);
  if (!Unseal(key, data, nonce, bound, out.data()))
    throw VaultError(VaultProblem::WrongPassword, "The password is not right, or the file is damaged.");
  return out;
}

}  // namespace howl
