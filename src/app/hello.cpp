// C++/WinRT and WRL do not mix well in one header, so this file keeps to itself.
#include <windows.h>
#include <unknwn.h>

#include <bcrypt.h>
#include <robuffer.h>
#include <sodium.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Security.Credentials.h>
#include <winrt/Windows.Security.Cryptography.Core.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.UI.h>

#include "app/app.h"
#include "app/hello.h"

namespace howl::hello {

using namespace winrt::Windows::Foundation;
using namespace winrt::Windows::Security::Credentials;
using winrt::Windows::Storage::Streams::Buffer;
using winrt::Windows::Storage::Streams::IBuffer;

static unsigned char* Bytes(const IBuffer& buffer) {
  unsigned char* p = nullptr;
  winrt::check_hresult(buffer.as<::Windows::Storage::Streams::IBufferByteAccess>()->Buffer(&p));
  return p;
}
static IBuffer Copy(const Challenge& challenge) {
  Buffer buffer((uint32_t)challenge.size());
  buffer.Length((uint32_t)challenge.size());
  memcpy(Bytes(buffer), challenge.data(), challenge.size());
  return buffer;
}
static winrt::Windows::UI::WindowId Id(HWND window) { return {(uint64_t)(uintptr_t)window}; }

// Runs `f` on the UI thread with the result, or with nullptr when the operation failed.
template <class T>
static void Then(const IAsyncOperation<T>& operation, std::function<void(T)> f) {
  operation.Completed([f](const IAsyncOperation<T>& done, AsyncStatus status) {
    auto result = std::make_shared<std::optional<T>>();
    if (status == AsyncStatus::Completed) *result = done.GetResults();
    App::Get().Post([f, result] { f(*result ? **result : T{nullptr}); });
  });
}
template <class F>
static void Try(const Done& done, F&& f) {
  try {
    f();
  } catch (const winrt::hresult_error&) {
    done(std::nullopt, "Windows Hello is not available.");
  }
}

static std::string Explain(KeyCredentialStatus status) {
  switch (status) {
    case KeyCredentialStatus::UserCanceled:
    case KeyCredentialStatus::UserPrefersPassword: return "";
    case KeyCredentialStatus::NotFound: return "Windows no longer has the key. Turn Windows Hello on again in Settings.";
    case KeyCredentialStatus::SecurityDeviceLocked: return "The security device is locked.";
    default: return "Windows Hello did not work.";
  }
}

// PKCS #1 v1.5 has no random part. With PSS every signature differs, and nothing could ever be
// unwrapped again.
static bool IsPlainRsa(const KeyCredential& key, const Challenge& challenge, const IBuffer& signature) {
  IBuffer blob = key.RetrievePublicKey(winrt::Windows::Security::Cryptography::Core::CryptographicPublicKeyBlobType::BCryptPublicKey);
  unsigned char hash[32];
  BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, (PUCHAR)challenge.data(), (ULONG)challenge.size(), hash, sizeof hash);
  BCRYPT_KEY_HANDLE handle = nullptr;
  if (BCryptImportKeyPair(BCRYPT_RSA_ALG_HANDLE, nullptr, BCRYPT_RSAPUBLIC_BLOB, &handle, Bytes(blob), blob.Length(), 0) < 0)
    return false;
  BCRYPT_PKCS1_PADDING_INFO padding{BCRYPT_SHA256_ALGORITHM};
  bool ok = BCryptVerifySignature(handle, &padding, hash, sizeof hash, Bytes(signature), signature.Length(), BCRYPT_PAD_PKCS1) >= 0;
  BCryptDestroyKey(handle);
  return ok;
}

static void SignWith(HWND window, const KeyCredential& key, const Challenge& challenge, bool check, Done done) {
  IBuffer data = Copy(challenge);
  auto windowed = key.try_as<IKeyCredentialWithWindow>();
  auto operation = windowed ? windowed.RequestSignForWindowAsync(Id(window), data) : key.RequestSignAsync(data);
  Then<KeyCredentialOperationResult>(operation, [key, challenge, check, done](KeyCredentialOperationResult result) {
    Try(done, [&] {
      if (!result) return done(std::nullopt, "Windows Hello did not work.");
      if (result.Status() != KeyCredentialStatus::Success) return done(std::nullopt, Explain(result.Status()));
      IBuffer signature = result.Result();
      if (check && !IsPlainRsa(key, challenge, signature))
        return done(std::nullopt, "This computer's Windows Hello key cannot be used for this.");
      SecretKey secret;
      {
        SecretKey::Access access(secret);
        static constexpr char kContext[] = "howl hello secret";
        crypto_generichash_state state;
        crypto_generichash_init(&state, reinterpret_cast<const unsigned char*>(kContext), sizeof kContext - 1, SecretKey::kSize);
        crypto_generichash_update(&state, Bytes(signature), signature.Length());
        crypto_generichash_final(&state, access.data(), SecretKey::kSize);
        sodium_memzero(&state, sizeof state);
      }
      sodium_memzero(Bytes(signature), signature.Length());
      done(std::move(secret), "");
    });
  });
}

void Available(std::function<void(bool)> done) {
  try {
    KeyCredentialManager::IsSupportedAsync().Completed([done](const IAsyncOperation<bool>& op, AsyncStatus status) {
      bool yes = status == AsyncStatus::Completed && op.GetResults();
      App::Get().Post([done, yes] { done(yes); });
    });
  } catch (const winrt::hresult_error&) {
    done(false);
  }
}

void Create(HWND window, const std::wstring& name, const Challenge& challenge, Done done) {
  Try(done, [&] {
    auto operation = [&] {
      try {
        return KeyCredentialManager::RequestCreateForWindowAsync(Id(window), name, KeyCredentialCreationOption::ReplaceExisting);
      } catch (const winrt::hresult_error&) {  // older Windows 11
        return KeyCredentialManager::RequestCreateAsync(name, KeyCredentialCreationOption::ReplaceExisting);
      }
    }();
    Then<KeyCredentialRetrievalResult>(operation, [window, challenge, done](KeyCredentialRetrievalResult result) {
      Try(done, [&] {
        if (!result) return done(std::nullopt, "Windows Hello did not work.");
        if (result.Status() != KeyCredentialStatus::Success) return done(std::nullopt, Explain(result.Status()));
        SignWith(window, result.Credential(), challenge, true, done);
      });
    });
  });
}

void Sign(HWND window, const std::wstring& name, const Challenge& challenge, Done done) {
  Try(done, [&] {
    Then<KeyCredentialRetrievalResult>(KeyCredentialManager::OpenAsync(name),
                                       [window, challenge, done](KeyCredentialRetrievalResult result) {
                                         Try(done, [&] {
                                           if (!result) return done(std::nullopt, "Windows Hello did not work.");
                                           if (result.Status() != KeyCredentialStatus::Success)
                                             return done(std::nullopt, Explain(result.Status()));
                                           SignWith(window, result.Credential(), challenge, false, done);
                                         });
                                       });
  });
}

void Delete(const std::wstring& name) {
  try {
    KeyCredentialManager::DeleteAsync(name);
  } catch (const winrt::hresult_error&) {
  }
}

}  // namespace howl::hello
