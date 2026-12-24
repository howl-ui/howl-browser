#include "app/resources.h"

#include "app/common.h"

namespace howl {

std::string_view EmbeddedFile(std::string_view name) {
  HMODULE module = GetModuleHandleW(nullptr);
  std::wstring wide = Widen(name);
  CharUpperW(wide.data());
  HRSRC found = FindResourceW(module, wide.c_str(), L"FILES");
  if (!found) return {};
  return {static_cast<const char*>(LockResource(LoadResource(module, found))), SizeofResource(module, found)};
}

}  // namespace howl
