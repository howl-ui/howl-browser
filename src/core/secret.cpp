#include "core/secret.h"

#include <windows.h>

#include <sodium.h>
#include <werapi.h>

#include <algorithm>
#include <new>
#include <stdexcept>
#include <utility>

namespace howl {

void InitCrypto() {
  if (sodium_init() < 0) throw std::runtime_error("libsodium could not start");
  // Locked pages count against the minimum working set, whose default is about 200 KB.
  SetProcessWorkingSetSizeEx(GetCurrentProcess(), 24u << 20, 1024u << 20,
                             QUOTA_LIMITS_HARDWS_MIN_DISABLE | QUOTA_LIMITS_HARDWS_MAX_DISABLE);
}

static unsigned char* Allocate(size_t size) {
  auto* p = static_cast<unsigned char*>(sodium_malloc(size));
  if (!p) throw std::bad_alloc();
  sodium_memzero(p, size);
  WerRegisterExcludedMemoryBlock(p, (DWORD)size);  // a second line of defence; may run out of slots
  return p;
}
static void Release(unsigned char* p) {
  if (!p) return;
  WerUnregisterExcludedMemoryBlock(p);
  sodium_free(p);  // wipes
}

SecureBytes::SecureBytes(size_t size) : size_(size), capacity_(size) {
  if (size) data_ = Allocate(size);
}
SecureBytes SecureBytes::Copy(std::string_view text) {
  SecureBytes out(text.size());
  if (!text.empty()) memcpy(out.data_, text.data(), text.size());
  return out;
}
SecureBytes SecureBytes::FromWide(std::wstring_view text) {
  if (text.empty()) return {};
  int n = WideCharToMultiByte(CP_UTF8, 0, text.data(), (int)text.size(), nullptr, 0, nullptr, nullptr);
  SecureBytes out((size_t)n);
  WideCharToMultiByte(CP_UTF8, 0, text.data(), (int)text.size(), reinterpret_cast<char*>(out.data_), n, nullptr, nullptr);
  return out;
}
SecureBytes SecureBytes::FromHex(std::wstring_view hex) {
  auto digit = [](wchar_t c) {
    return c >= L'0' && c <= L'9' ? c - L'0' : c >= L'a' && c <= L'f' ? c - L'a' + 10 : -1;
  };
  if (hex.empty() || hex.size() % 2) return {};
  SecureBytes out(hex.size() / 2);
  for (size_t i = 0; i < out.size_; i++) {
    int high = digit(hex[2 * i]), low = digit(hex[2 * i + 1]);
    if (high < 0 || low < 0) return {};
    out.data_[i] = (unsigned char)(high << 4 | low);
  }
  return out;
}
SecureBytes::SecureBytes(SecureBytes&& o) noexcept
    : data_(std::exchange(o.data_, nullptr)), size_(std::exchange(o.size_, 0)), capacity_(std::exchange(o.capacity_, 0)) {}
SecureBytes& SecureBytes::operator=(SecureBytes&& o) noexcept {
  if (this != &o) {
    Release(data_);
    data_ = std::exchange(o.data_, nullptr);
    size_ = std::exchange(o.size_, 0);
    capacity_ = std::exchange(o.capacity_, 0);
  }
  return *this;
}
SecureBytes::~SecureBytes() { Release(data_); }

void SecureBytes::Shrink(size_t size) {
  if (size >= size_) return;
  sodium_memzero(data_ + size, size_ - size);
  size_ = size;
}
bool SecureBytes::Equals(const SecureBytes& o) const {
  return size_ == o.size_ && (size_ == 0 || sodium_memcmp(data_, o.data_, size_) == 0);
}

SecretKey::SecretKey() : data_(Allocate(kSize)) { sodium_mprotect_noaccess(data_); }
SecretKey SecretKey::Random() {
  SecretKey key;
  Access access(key);
  randombytes_buf(access.data(), kSize);
  return key;
}
SecretKey::SecretKey(SecretKey&& o) noexcept : data_(std::exchange(o.data_, nullptr)) {}
SecretKey& SecretKey::operator=(SecretKey&& o) noexcept {
  if (this != &o) {
    Release(data_);
    data_ = std::exchange(o.data_, nullptr);
  }
  return *this;
}
SecretKey::~SecretKey() { Release(data_); }

SecretKey::Access::Access(const SecretKey& key) : key_(key) {
  if (key.data_ && key.users_++ == 0) sodium_mprotect_readwrite(key.data_);
}
SecretKey::Access::~Access() {
  if (key_.data_ && --key_.users_ == 0) sodium_mprotect_noaccess(key_.data_);
}

void RandomBytes(void* out, size_t size) { randombytes_buf(out, size); }
void Wipe(std::string& text) {
  if (!text.empty()) sodium_memzero(text.data(), text.size());
  text.clear();
}
void Wipe(wchar_t* text) {
  if (text) sodium_memzero(text, wcslen(text) * sizeof(wchar_t));
}
SecureBytes CutSecret(wchar_t* json, std::wstring_view key) {
  wchar_t* begin = wcsstr(json, std::wstring(key).c_str());
  if (!begin) return {};
  begin += key.size();
  wchar_t* end = begin;
  while ((*end >= L'0' && *end <= L'9') || (*end >= L'a' && *end <= L'f')) end++;
  SecureBytes out = SecureBytes::FromHex({begin, (size_t)(end - begin)});
  for (volatile wchar_t* p = begin; p < end; p = p + 1) *p = L'0';
  return out;
}
SecureBytes SpliceHex(std::wstring_view text, size_t at, const SecureBytes& secret) {
  static constexpr wchar_t kDigits[] = L"0123456789abcdef";
  SecureBytes out((text.size() + 2 * secret.size() + 1) * sizeof(wchar_t));
  auto* p = reinterpret_cast<wchar_t*>(out.data());
  p = std::copy_n(text.data(), at, p);
  for (size_t i = 0; i < secret.size(); i++) {
    *p++ = kDigits[secret.data()[i] >> 4];
    *p++ = kDigits[secret.data()[i] & 15];
  }
  std::copy(text.begin() + at, text.end(), p);
  return out;
}
std::string ToHex(std::span<const unsigned char> bytes) {
  std::string out(bytes.size() * 2 + 1, '\0');
  sodium_bin2hex(out.data(), out.size(), bytes.data(), bytes.size());
  out.pop_back();
  return out;
}

}  // namespace howl
