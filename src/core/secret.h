#pragma once
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace howl {

// Memory for secrets: libsodium's guarded allocator, locked against paging where the working set
// allows, left out of Windows Error Reporting dumps, and wiped when released.
class SecureBytes {
 public:
  SecureBytes() = default;
  explicit SecureBytes(size_t size);  // zeroed
  static SecureBytes Copy(std::string_view text);
  static SecureBytes FromWide(std::wstring_view text);      // as UTF-8
  static SecureBytes FromHex(std::wstring_view hex);        // empty when malformed
  SecureBytes(SecureBytes&& other) noexcept;
  SecureBytes& operator=(SecureBytes&& other) noexcept;
  ~SecureBytes();

  unsigned char* data() { return data_; }
  const unsigned char* data() const { return data_; }
  size_t size() const { return size_; }
  bool empty() const { return size_ == 0; }
  std::string_view view() const { return {reinterpret_cast<const char*>(data_), size_}; }
  SecureBytes Clone() const { return Copy(view()); }
  void Shrink(size_t size);  // wipes the rest
  bool Equals(const SecureBytes& other) const;  // constant time for equal lengths

 private:
  unsigned char* data_ = nullptr;
  size_t size_ = 0, capacity_ = 0;
};

// A 256-bit key. Its page cannot even be read while no Access object is alive, so a full memory
// dump of an idle process does not contain it.
class SecretKey {
 public:
  static constexpr size_t kSize = 32;
  SecretKey();
  static SecretKey Random();
  SecretKey(SecretKey&& other) noexcept;
  SecretKey& operator=(SecretKey&& other) noexcept;
  ~SecretKey();
  explicit operator bool() const { return data_ != nullptr; }

  class Access {
   public:
    explicit Access(const SecretKey& key);
    ~Access();
    Access(const Access&) = delete;
    Access& operator=(const Access&) = delete;
    unsigned char* data() const { return key_.data_; }

   private:
    const SecretKey& key_;
  };

 private:
  unsigned char* data_ = nullptr;
  mutable int users_ = 0;
};

void InitCrypto();  // once, before anything else here
void RandomBytes(void* out, size_t size);
void Wipe(std::string& text);
void Wipe(wchar_t* text);  // up to the terminator
// Finds `key` in `json`, decodes the hexadecimal digits that follow it and overwrites them with
// zeros in place. Hex needs no escaping, so nothing but this function has to look at the value.
SecureBytes CutSecret(wchar_t* json, std::wstring_view key);
// `text` with `secret` in hexadecimal inserted at `at`, and a terminator.
SecureBytes SpliceHex(std::wstring_view text, size_t at, const SecureBytes& secret);
std::string ToHex(std::span<const unsigned char> bytes);  // for identifiers, not for secrets

}  // namespace howl
