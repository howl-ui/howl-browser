#pragma once
#include <string_view>

#define IDI_APP 1

namespace howl {
// Files embedded in the executable. Empty when there is no such file.
std::string_view EmbeddedFile(std::string_view name);
}  // namespace howl
