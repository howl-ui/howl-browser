#include "app/net.h"

#include <windows.h>

#include <winhttp.h>

namespace howl {

bool Download(const wchar_t* host, const std::wstring& path, const wchar_t* headers, std::string& out) {
  struct Handle {
    HINTERNET h;
    ~Handle() {
      if (h) WinHttpCloseHandle(h);
    }
  };
  Handle session{WinHttpOpen(L"HowlBrowser", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0)};
  if (!session.h) return false;
  WinHttpSetTimeouts(session.h, 15000, 15000, 15000, 30000);
  Handle connection{WinHttpConnect(session.h, host, INTERNET_DEFAULT_HTTPS_PORT, 0)};
  if (!connection.h) return false;
  Handle request{WinHttpOpenRequest(connection.h, L"GET", path.c_str(), nullptr, nullptr, nullptr, WINHTTP_FLAG_SECURE)};
  DWORD decode = WINHTTP_DECOMPRESSION_FLAG_ALL;
  if (request.h) WinHttpSetOption(request.h, WINHTTP_OPTION_DECOMPRESSION, &decode, sizeof decode);
  if (!request.h || !WinHttpSendRequest(request.h, headers, headers ? (DWORD)-1 : 0, nullptr, 0, 0, 0) || !WinHttpReceiveResponse(request.h, nullptr))
    return false;
  DWORD status = 0, size = sizeof status;
  WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &size, nullptr);
  if (status != 200) return false;
  char buffer[65536];
  for (DWORD read = 0;; ) {
    if (!WinHttpReadData(request.h, buffer, sizeof buffer, &read)) return false;
    if (!read) return true;
    out.append(buffer, read);
    if (out.size() > 32u << 20) return false;
  }
}

}  // namespace howl
