#pragma once
#include <array>
#include <functional>
#include <optional>
#include <string>

#include "app/common.h"
#include "core/secret.h"

namespace howl {

// Windows Hello as a second way into the vault. Windows keeps an RSA key for us, in the TPM where
// there is one, and signs with it only after a face, fingerprint or PIN. The signature of a fixed
// random challenge is turned into the key that unwraps the vault key, so without the gesture
// there is nothing to decrypt with. All callbacks arrive on the UI thread.
namespace hello {

using Challenge = std::array<unsigned char, 32>;
using Done = std::function<void(std::optional<SecretKey> secret, std::string problem)>;  // both empty: cancelled

void Available(std::function<void(bool)> done);
// Replaces any earlier key of this name. Fails unless the signature is of the kind that always
// comes out the same.
void Create(HWND window, const std::wstring& name, const Challenge& challenge, Done done);
void Sign(HWND window, const std::wstring& name, const Challenge& challenge, Done done);
void Delete(const std::wstring& name);

}  // namespace hello
}  // namespace howl
