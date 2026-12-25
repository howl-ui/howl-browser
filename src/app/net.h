#pragma once
#include <string>

namespace howl {
// The browser's own requests, all of them: filter lists, new versions and, if turned on, the breach
// check. HTTPS only, blocking, for use on a worker thread. False unless the server answers 200.
bool Download(const wchar_t* host, const std::wstring& path, const wchar_t* headers, std::string& out);
}  // namespace howl
