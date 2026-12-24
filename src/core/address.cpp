#include "core/address.h"

#include <windows.h>

#include "core/text.h"

namespace howl {

static bool ValidPort(std::string_view p) {
  if (p.empty() || p.size() > 5) return false;
  int v = 0;
  for (char c : p) {
    if (!IsDigit(c)) return false;
    v = v * 10 + c - '0';
  }
  return v <= 65535;
}

std::optional<UrlParts> SplitUrl(std::string_view url) {
  size_t colon = url.find("://");
  if (colon == url.npos || colon == 0) return std::nullopt;
  for (char c : url.substr(0, colon))
    if (!IsAlnum(c) && c != '+' && c != '-' && c != '.') return std::nullopt;
  UrlParts out;
  out.scheme = Lower(url.substr(0, colon));
  url.remove_prefix(colon + 3);
  size_t end = url.find_first_of("/?#\\");
  std::string_view authority = url.substr(0, end);
  if (end != url.npos) out.rest = url.substr(end);
  if (size_t at = authority.rfind('@'); at != authority.npos) authority.remove_prefix(at + 1);
  size_t bracket = authority.rfind(']');
  size_t port = authority.rfind(':');
  if (port != authority.npos && (bracket == authority.npos || port > bracket)) {
    out.port = authority.substr(port + 1);
    authority = authority.substr(0, port);
  }
  out.host = Lower(authority);
  return out;
}

std::string HostOf(std::string_view url) {
  auto parts = SplitUrl(url);
  return parts ? parts->host : std::string();
}

std::string OriginOf(std::string_view url) {
  auto parts = SplitUrl(url);
  if (!parts) return {};
  std::string out = parts->scheme + "://" + parts->host;
  bool standard = (parts->scheme == "https" && parts->port == "443") ||
                  (parts->scheme == "http" && parts->port == "80");
  if (!parts->port.empty() && !standard) out += ":" + parts->port;
  return out;
}

static std::string ToAsciiHost(std::string_view host) {
  bool ascii = true;
  for (char c : host) ascii &= (c & 0x80) == 0;
  if (ascii) return Lower(host);
  std::wstring wide = Widen(host);
  wchar_t buf[256];
  int n = IdnToAscii(0, wide.c_str(), (int)wide.size(), buf, 256);
  return n > 0 ? Lower(Narrow({buf, (size_t)n})) : std::string();
}

static bool ValidHostChars(std::string_view host) {
  if (host.empty() || host.size() > 253) return false;
  for (auto label : Split(host, '.')) {
    if (label.empty() || label.size() > 63 || label.front() == '-' || label.back() == '-') return false;
    for (char c : label)
      if (!IsAlnum(c) && c != '-' && c != '_') return false;
  }
  return true;
}

static std::string EscapeSpaces(std::string_view s) {
  std::string out;
  for (char c : s) {
    if (c == ' ') out += "%20";
    else out += c;
  }
  return out;
}

Address ParseAddress(std::string_view input, const PublicSuffixes& suffixes) {
  input = Trim(input);
  if (input.empty()) return {};
  auto search = [&](std::string_view terms) { return Address{AddressKind::Search, std::string(terms)}; };
  auto url = [](std::string u, bool guessed = false) { return Address{AddressKind::Url, std::move(u), guessed}; };

  if (input.front() == '?') {
    auto terms = Trim(input.substr(1));
    return terms.empty() ? Address{} : search(terms);
  }

  // Windows paths: C:\dir\file and \\server\share.
  bool drive = input.size() >= 3 && IsAlnum(input[0]) && !IsDigit(input[0]) && input[1] == ':' &&
               (input[2] == '\\' || input[2] == '/');
  if (drive || input.starts_with("\\\\")) {
    std::string path = drive ? "file:///" : "file:";
    for (char c : input) {
      if (c == '\\') path += '/';
      else if (c == '%') path += "%25";
      else if (c == '#') path += "%23";
      else if (c == '?') path += "%3F";
      else if (c == ' ') path += "%20";
      else path += c;
    }
    return url(path);
  }

  std::string lower = Lower(input);
  for (std::string_view scheme : {"http://", "https://", "file://", "howl://", "ftp://"}) {
    if (!lower.starts_with(scheme)) continue;
    if (input.size() == scheme.size()) return search(input);
    return url(std::string(scheme) + EscapeSpaces(input.substr(scheme.size())));
  }
  for (std::string_view scheme : {"about:", "data:", "view-source:", "mailto:", "tel:", "blob:"})
    if (lower.starts_with(scheme) && input.size() > scheme.size()) return url(EscapeSpaces(input));

  // What is left is a bare host with an optional port and path, or a search.
  size_t end = input.find_first_of("/?#");
  std::string_view authority = input.substr(0, end);
  std::string_view rest = end == input.npos ? std::string_view() : input.substr(end);
  if (authority.empty() || authority.find_first_of(" \t@\\\"") != authority.npos) return search(input);

  std::string_view host = authority, port;
  size_t colon = authority.rfind(':'), bracket = authority.rfind(']');
  if (colon != authority.npos && (bracket == authority.npos || colon > bracket)) {
    host = authority.substr(0, colon);
    port = authority.substr(colon + 1);
    if (!ValidPort(port)) return search(input);
  }

  std::string suffix = (port.empty() ? "" : ":" + std::string(port)) + EscapeSpaces(rest);
  if (host.starts_with('[')) {
    bool ok = host.ends_with(']') && host.size() > 4 && host.find(':') != host.npos;
    for (char c : host.substr(1, ok ? host.size() - 2 : 0))
      ok &= IsDigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F') || c == ':' || c == '.';
    return ok ? url("http://" + Lower(host) + suffix) : search(input);
  }

  std::string ascii = ToAsciiHost(host);
  if (ascii.ends_with('.') && ascii.size() > 1) ascii.pop_back();
  if (!ValidHostChars(ascii)) return search(input);
  bool local = ascii == "localhost" || ascii.ends_with(".localhost");
  if (local || IsIpAddress(ascii)) return url("http://" + ascii + suffix);

  if (ascii.find('.') == ascii.npos) {
    // "router/" and "nas:5000/x" are intranet hosts; a lone word or "tcp/ip" is a search.
    if (!port.empty() || (rest.ends_with('/') && rest.find(' ') == rest.npos))
      return url("http://" + ascii + suffix);
    return search(input);
  }

  bool numeric = true;  // 3.14 or 1.2.3 is not a host
  for (char c : ascii) numeric &= IsDigit(c) || c == '.';
  if (numeric) return search(input);
  if (suffixes.SuffixLength(ascii) > 0 || !port.empty() || rest.starts_with('/'))
    return url("https://" + ascii + suffix, true);
  return search(input);
}

std::string SearchUrl(std::string_view url_template, std::string_view terms) {
  std::string out(url_template);
  size_t at = out.find("%s");
  return at == out.npos ? out + PercentEncode(terms) : out.replace(at, 2, PercentEncode(terms));
}

}  // namespace howl
