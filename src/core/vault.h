#pragma once
#include <array>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/database.h"
#include "core/secret.h"

namespace howl {

enum class VaultProblem {
  WrongPassword,  // or a header that was tampered with; the two cannot be told apart
  Damaged,        // not a vault, or unreadable
  UnsafeHeader,   // key derivation settings below the floor or absurdly high
  Newer,          // written by a later version
  ReadOnly,       // some entries are damaged or missing, so nothing may be written
  Locked,
  Memory,
};
struct VaultError : std::runtime_error {
  VaultError(VaultProblem p, const char* text) : runtime_error(text), problem(p) {}  // never holds secrets
  VaultProblem problem;
};

// Argon2id settings, stored next to what they protect.
struct KdfParams {
  static constexpr int64_t kMinOps = 3, kMaxOps = 32;
  static constexpr int64_t kMinMemory = 64ll << 20, kMaxMemory = 1024ll << 20;
  int64_t ops = kMinOps, memory = kMinMemory;
  std::array<unsigned char, 16> salt{};

  static KdfParams Floor();                     // with a fresh salt
  static KdfParams Calibrate(int target_ms);    // slow: measures this computer
  void Check() const;                           // throws UnsafeHeader
};
SecretKey DeriveKey(const SecureBytes& password, const KdfParams& params);  // slow, any thread

struct LoginFields {
  std::string url, title, username;
  bool siblings = false;  // also offered on sibling subdomains
};
struct Login : LoginFields {
  std::string id, origin;
  int64_t created = 0, modified = 0, used = 0;
  bool weak = false, reused = false, has_notes = false;
};
// One addition or edit. Without an id it is an addition; null secrets stay as they are.
struct LoginChange {
  std::string id;
  LoginFields fields;
  std::optional<SecureBytes> password, notes;
  int64_t created = 0, modified = 0, used = 0;  // 0: now, or unchanged
};

// The encrypted store. See SECURITY.md for the format. Not thread-safe; only DeriveKey may run
// elsewhere.
class Vault {
 public:
  static constexpr int kSchema = 1;

  explicit Vault(std::filesystem::path file) : file_(std::move(file)) {}
  bool exists() const;
  bool unlocked() const { return key_.has_value(); }
  int damaged() const { return damaged_; }  // entries that are unreadable or missing

  void Create(const KdfParams& params, const SecretKey& wrap);  // ends up unlocked
  KdfParams Params();                                           // checked against the limits
  void Unlock(const SecretKey& wrap);                           // throws WrongPassword
  void Verify(const SecretKey& wrap);
  void Lock();
  void ChangePassword(const SecretKey& old_wrap, const KdfParams& params, const SecretKey& new_wrap);
  void Rotate(const SecretKey& wrap);  // a new vault key; every entry is encrypted again

  // Windows Hello: a second wrap of the vault key under a secret only the Hello key can produce.
  struct HelloWrap {
    std::array<unsigned char, 32> challenge;
  };
  std::optional<HelloWrap> Hello();
  void EnableHello(const HelloWrap& hello, const SecretKey& secret);
  void UnlockWithHello(const SecretKey& secret);
  void DisableHello();

  const std::vector<Login>& logins() const { return logins_; }
  const Login* Find(const std::string& id) const;
  // All or nothing. Returns the ids in order.
  std::vector<std::string> Apply(std::vector<LoginChange> changes);
  void Remove(const std::string& id);
  void Used(const std::string& id, int64_t time);
  SecureBytes Password(const std::string& id);
  SecureBytes Notes(const std::string& id);

 private:
  struct Header;
  struct Plain;
  Database& Db();
  Header ReadHeader();
  SecretKey Unwrap(const Header& header, const SecretKey& wrap);
  void Open(SecretKey key);
  void LoadIndex();
  void Index(const std::string& id, const Plain& plain);
  void MarkReused();
  void RequireWritable() const;
  SecureBytes Decrypt(const SecretKey& key, const std::string& id, std::string_view nonce, std::string_view data);
  Plain Read(const std::string& id);
  void Write(const SecretKey& key, const std::string& id, const SecureBytes& plain);
  std::string Manifest(const SecretKey& key);
  void DropBackups();

  std::filesystem::path file_;
  std::unique_ptr<Database> db_;
  std::optional<SecretKey> key_, fingerprint_key_;
  std::vector<Login> logins_;
  std::vector<std::array<unsigned char, 16>> fingerprints_;  // keyed hashes of the passwords, to find reuse
  int damaged_ = 0;
};

// Runs steps[version]... until `target`, all in one transaction, after copying the database to
// "<file>.v<version>.bak". A step that throws leaves everything as it was.
void MigrateDatabase(Database& db, const std::filesystem::path& file, int target,
                     const std::vector<std::function<void(Database&)>>& steps);

// Encrypted export files: a header with its own Argon2id settings, then one sealed block.
SecureBytes OpenExport(std::string_view file, const SecretKey& key);  // throws WrongPassword
std::string SealExport(const SecureBytes& content, const KdfParams& params, const SecretKey& key);
KdfParams ExportParams(std::string_view file);  // throws Damaged or UnsafeHeader
bool IsExport(std::string_view file);

}  // namespace howl
