#include "caldav.h"
#include "ical.h"

#include <windows.h>
#include <winhttp.h>
#include <sstream>
#include <algorithm>
#include <stdexcept>
#include <cctype>

#pragma comment(lib, "winhttp.lib")

namespace {

struct UrlParts {
  bool https = true;
  std::wstring host;
  INTERNET_PORT port = INTERNET_DEFAULT_HTTPS_PORT;
  std::wstring path;
};

bool ParseUrl(const std::wstring& url, UrlParts& out) {
  URL_COMPONENTS uc{};
  uc.dwStructSize = sizeof(uc);
  wchar_t host[256]{};
  wchar_t path[2048]{};
  wchar_t extra[1024]{};
  uc.lpszHostName = host;
  uc.dwHostNameLength = 256;
  uc.lpszUrlPath = path;
  uc.dwUrlPathLength = 2048;
  uc.lpszExtraInfo = extra;
  uc.dwExtraInfoLength = 1024;
  if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) return false;
  out.https = (uc.nScheme == INTERNET_SCHEME_HTTPS);
  out.host.assign(host, uc.dwHostNameLength);
  out.port = uc.nPort;
  out.path.assign(path, uc.dwUrlPathLength);
  if (uc.dwExtraInfoLength) out.path.append(extra, uc.dwExtraInfoLength);
  if (out.path.empty()) out.path = L"/";
  return true;
}

bool EqualHostInsensitive(const std::wstring& a, const std::wstring& b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    if (towlower(a[i]) != towlower(b[i])) return false;
  }
  return true;
}

bool SameOrigin(const UrlParts& a, const UrlParts& b) {
  return a.https == b.https && a.port == b.port && EqualHostInsensitive(a.host, b.host);
}

/** Refuse to send Basic Auth to a host/scheme other than the configured calendar. */
bool UrlAllowedForCredentials(const std::wstring& originUrl, const std::wstring& targetUrl,
                              std::wstring& errorOut) {
  UrlParts origin{}, target{};
  if (!ParseUrl(originUrl, origin) || !ParseUrl(targetUrl, target)) {
    errorOut = L"URL inválida.";
    return false;
  }
  if (!SameOrigin(origin, target)) {
    errorOut =
        L"Se rechazó una URL del servidor fuera del host configurado (protección de credenciales).";
    return false;
  }
  return true;
}

std::string BasicAuthHeader(const std::wstring& user, const std::wstring& pass) {
  std::string creds = WideToUtf8(user) + ":" + WideToUtf8(pass);
  static const char* b64 =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string enc;
  const unsigned char* data = (const unsigned char*)creds.data();
  size_t len = creds.size();
  for (size_t i = 0; i < len; i += 3) {
    unsigned n = data[i] << 16;
    if (i + 1 < len) n |= data[i + 1] << 8;
    if (i + 2 < len) n |= data[i + 2];
    enc.push_back(b64[(n >> 18) & 63]);
    enc.push_back(b64[(n >> 12) & 63]);
    enc.push_back(i + 1 < len ? b64[(n >> 6) & 63] : '=');
    enc.push_back(i + 2 < len ? b64[n & 63] : '=');
  }
  SecureZeroMemory(creds.data(), creds.size());
  return "Authorization: Basic " + enc + "\r\n";
}

struct HttpResult {
  int status = 0;
  std::string body;
  std::wstring etag;
  std::wstring error;
};

HttpResult HttpRequest(const std::wstring& url, const std::wstring& method,
                       const std::wstring& user, const std::wstring& pass,
                       const std::string& body, const std::wstring& contentType,
                       const std::wstring& depth = L"",
                       const std::wstring& ifMatch = L"") {
  HttpResult result;
  UrlParts parts;
  if (!ParseUrl(url, parts)) {
    result.error = L"URL inválida.";
    return result;
  }

  HINTERNET hSession = WinHttpOpen(L"ClienteCalDAV/1.1", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                   WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
  if (!hSession) {
    result.error = L"No se pudo iniciar WinHTTP.";
    return result;
  }

  // Generous timeouts for slow CalDAV servers
  DWORD timeout = 60000;
  WinHttpSetTimeouts(hSession, timeout, timeout, timeout, timeout);

  HINTERNET hConnect = WinHttpConnect(hSession, parts.host.c_str(), parts.port, 0);
  if (!hConnect) {
    WinHttpCloseHandle(hSession);
    result.error = L"No se pudo conectar al host.";
    return result;
  }

  DWORD flags = parts.https ? WINHTTP_FLAG_SECURE : 0;
  HINTERNET hRequest =
      WinHttpOpenRequest(hConnect, method.c_str(), parts.path.c_str(), nullptr,
                         WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
  if (!hRequest) {
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    result.error = L"No se pudo abrir la petición HTTP.";
    return result;
  }

  std::wstring headers;
  headers += Utf8ToWide(BasicAuthHeader(user, pass));
  if (!contentType.empty())
    headers += L"Content-Type: " + contentType + L"\r\n";
  if (!depth.empty()) headers += L"Depth: " + depth + L"\r\n";
  if (!ifMatch.empty()) headers += L"If-Match: " + ifMatch + L"\r\n";

  BOOL ok = WinHttpSendRequest(hRequest, headers.c_str(), (DWORD)-1L,
                               body.empty() ? WINHTTP_NO_REQUEST_DATA : (LPVOID)body.data(),
                               (DWORD)body.size(), (DWORD)body.size(), 0);
  if (!ok || !WinHttpReceiveResponse(hRequest, nullptr)) {
    result.error = L"Error de red al hablar con el servidor CalDAV.";
    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return result;
  }

  DWORD status = 0, statusSize = sizeof(status);
  WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                      WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX);
  result.status = (int)status;

  wchar_t etagBuf[512]{};
  DWORD etagLen = sizeof(etagBuf);
  if (WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_CUSTOM, L"ETag", etagBuf, &etagLen,
                          WINHTTP_NO_HEADER_INDEX)) {
    result.etag.assign(etagBuf);
  }

  std::string response;
  DWORD avail = 0;
  while (WinHttpQueryDataAvailable(hRequest, &avail) && avail > 0) {
    std::string chunk(avail, 0);
    DWORD read = 0;
    if (!WinHttpReadData(hRequest, chunk.data(), avail, &read)) break;
    chunk.resize(read);
    response += chunk;
  }
  result.body = std::move(response);

  WinHttpCloseHandle(hRequest);
  WinHttpCloseHandle(hConnect);
  WinHttpCloseHandle(hSession);
  return result;
}

std::wstring EnsureSlash(std::wstring u) {
  while (!u.empty() && u.back() == L'/') u.pop_back();
  return u + L"/";
}

std::wstring JoinUrl(const std::wstring& base, const std::wstring& rel) {
  // Absolute href: only accept if same origin as base (blocks credential exfiltration).
  if (rel.find(L"http://") == 0 || rel.find(L"https://") == 0) {
    std::wstring err;
    if (!UrlAllowedForCredentials(base, rel, err)) return {};
    return rel;
  }
  if (!rel.empty() && rel[0] == L'/') {
    UrlParts p;
    if (!ParseUrl(base, p)) return base;
    std::wstring scheme = p.https ? L"https://" : L"http://";
    std::wstring port;
    if ((p.https && p.port != 443) || (!p.https && p.port != 80))
      port = L":" + std::to_wstring(p.port);
    return scheme + p.host + port + rel;
  }
  std::wstring b = base;
  if (!b.empty() && b.back() != L'/') b += L'/';
  return b + rel;
}

HttpResult AuthHttpRequest(const ConnectionConfig& cfg, const std::wstring& url,
                           const std::wstring& method, const std::string& body,
                           const std::wstring& contentType, const std::wstring& depth = L"",
                           const std::wstring& ifMatch = L"") {
  HttpResult result;
  const std::wstring& origin = !cfg.calendarUrl.empty() ? cfg.calendarUrl : cfg.serverUrl;
  if (!UrlAllowedForCredentials(origin, url, result.error)) return result;
  return HttpRequest(url, method, cfg.username, cfg.password, body, contentType, depth, ifMatch);
}

std::string XmlEscape(const std::string& s) {
  std::string o;
  for (char c : s) {
    if (c == '&') o += "&amp;";
    else if (c == '<') o += "&lt;";
    else if (c == '>') o += "&gt;";
    else if (c == '"') o += "&quot;";
    else o += c;
  }
  return o;
}

std::string DecodeXmlEntities(const std::string& inner) {
  std::string un;
  un.reserve(inner.size());
  for (size_t i = 0; i < inner.size(); ++i) {
    if (inner[i] != '&') {
      un += inner[i];
      continue;
    }
    if (inner.compare(i, 5, "&amp;") == 0) {
      un += '&';
      i += 4;
    } else if (inner.compare(i, 4, "&lt;") == 0) {
      un += '<';
      i += 3;
    } else if (inner.compare(i, 4, "&gt;") == 0) {
      un += '>';
      i += 3;
    } else if (inner.compare(i, 6, "&quot;") == 0) {
      un += '"';
      i += 5;
    } else if (inner.compare(i, 6, "&apos;") == 0) {
      un += '\'';
      i += 5;
    } else if (inner.compare(i, 2, "&#") == 0) {
      size_t end = inner.find(';', i);
      if (end == std::string::npos) {
        un += '&';
        continue;
      }
      std::string num = inner.substr(i + 2, end - (i + 2));
      unsigned long code = 0;
      if (!num.empty() && (num[0] == 'x' || num[0] == 'X'))
        code = strtoul(num.c_str() + 1, nullptr, 16);
      else
        code = strtoul(num.c_str(), nullptr, 10);
      if (code > 0 && code < 128)
        un += static_cast<char>(code);
      else if (code >= 128) {
        // encode as UTF-8
        if (code < 0x800) {
          un += static_cast<char>(0xC0 | (code >> 6));
          un += static_cast<char>(0x80 | (code & 0x3F));
        } else {
          un += static_cast<char>(0xE0 | (code >> 12));
          un += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
          un += static_cast<char>(0x80 | (code & 0x3F));
        }
      }
      i = end;
    } else {
      un += '&';
    }
  }
  return un;
}

std::string StripCdata(std::string s) {
  // Collapse one or more CDATA sections
  std::string out;
  size_t pos = 0;
  while (pos < s.size()) {
    size_t cdata = s.find("<![CDATA[", pos);
    if (cdata == std::string::npos) {
      out.append(s, pos, std::string::npos);
      break;
    }
    out.append(s, pos, cdata - pos);
    size_t start = cdata + 9;
    size_t end = s.find("]]>", start);
    if (end == std::string::npos) {
      out.append(s, start, std::string::npos);
      break;
    }
    out.append(s, start, end - start);
    pos = end + 3;
  }
  return out;
}

std::string ToLowerAscii(std::string s) {
  for (auto& c : s) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
  return s;
}

// Extract element text by local name (namespace-agnostic). Handles nested same-name poorly
// but calendar-data / href / displayname are flat.
std::string ExtractTagUtf8(const std::string& xml, const std::string& localName) {
  const std::string lowerXml = ToLowerAscii(xml);
  const std::string needle = ":" + ToLowerAscii(localName);
  const std::string bare = "<" + ToLowerAscii(localName);

  auto extractAt = [&](size_t tagStart) -> std::string {
    size_t gt = xml.find('>', tagStart);
    if (gt == std::string::npos) return {};
    // empty / self-closing
    if (xml[gt - 1] == '/') return {};
    // Find matching close tag: </...localName>
    std::string closeNeedle1 = "</" + localName;
    std::string closeNeedle2 = ":" + localName + ">";
    size_t search = gt + 1;
    while (search < xml.size()) {
      size_t close = lowerXml.find("</", search);
      if (close == std::string::npos) return {};
      size_t closeGt = xml.find('>', close);
      if (closeGt == std::string::npos) return {};
      std::string closeTag = ToLowerAscii(xml.substr(close, closeGt - close + 1));
      if (closeTag.find(":" + ToLowerAscii(localName) + ">") != std::string::npos ||
          closeTag.find("</" + ToLowerAscii(localName) + ">") != std::string::npos ||
          closeTag.find("</" + ToLowerAscii(localName) + " ") != std::string::npos) {
        std::string inner = xml.substr(gt + 1, close - (gt + 1));
        inner = StripCdata(inner);
        return DecodeXmlEntities(inner);
      }
      search = close + 2;
    }
    return {};
  };

  size_t pos = 0;
  while (true) {
    size_t a = lowerXml.find(needle, pos);
    size_t b = lowerXml.find(bare, pos);
    size_t hit = std::string::npos;
    if (a != std::string::npos && b != std::string::npos)
      hit = std::min(a, b);
    else if (a != std::string::npos)
      hit = a;
    else if (b != std::string::npos)
      hit = b;
    else
      break;

    size_t tagStart = xml.rfind('<', hit);
    if (tagStart == std::string::npos) {
      pos = hit + 1;
      continue;
    }
    // Ensure this is an opening tag for our element, not a false positive inside text
    std::string tagHead = ToLowerAscii(xml.substr(tagStart, std::min<size_t>(80, hit - tagStart + needle.size() + 5)));
    if (tagHead.find("</") == 0) {
      pos = hit + 1;
      continue;
    }
    std::string val = extractAt(tagStart);
    if (!val.empty() || xml.find('>', tagStart) != std::string::npos) {
      // Return even empty for explicit empty elements when we matched a real open tag
      size_t gt = xml.find('>', tagStart);
      if (gt != std::string::npos && xml[gt - 1] != '/') return val;
    }
    pos = hit + 1;
  }
  return {};
}

std::wstring ExtractTag(const std::string& xml, const std::string& localName) {
  return Utf8ToWide(ExtractTagUtf8(xml, localName));
}

bool TagIsCalendarCollection(const std::string& lowerXml) {
  // Match CalDAV collection marker, not calendar-home-set / calendar-proxy / etc.
  auto isCalendarToken = [](const std::string& s, size_t pos) -> bool {
    // pos points at 'c' of "calendar"
    if (s.compare(pos, 8, "calendar") != 0) return false;
    char next = (pos + 8 < s.size()) ? s[pos + 8] : '\0';
    // Accept calendar>, calendar/, calendar , calendar\t
    return next == '>' || next == '/' || next == ' ' || next == '\t' || next == '\r' ||
           next == '\n';
  };
  size_t rt = lowerXml.find("resourcetype");
  if (rt == std::string::npos) return false;
  size_t rtEnd = lowerXml.find("/resourcetype", rt + 12);
  std::string slice =
      lowerXml.substr(rt, rtEnd == std::string::npos ? 500 : (rtEnd - rt + 20));
  size_t pos = 0;
  while ((pos = slice.find("calendar", pos)) != std::string::npos) {
    if (isCalendarToken(slice, pos)) return true;
    pos += 8;
  }
  return false;
}

bool LooksLikeCalendar(const std::string& responseXml) {
  std::string lower = ToLowerAscii(responseXml);
  if (TagIsCalendarCollection(lower)) return true;
  // Some servers omit nested resourcetype calendar but advertise VEVENT support
  if (lower.find("supported-calendar-component-set") != std::string::npos &&
      lower.find("vevent") != std::string::npos &&
      lower.find("getctag") != std::string::npos)
    return true;
  return false;
}

std::vector<std::string> SplitResponses(const std::string& xml) {
  std::vector<std::string> parts;
  std::string lower = ToLowerAscii(xml);
  size_t pos = 0;
  while (pos < xml.size()) {
    size_t b = lower.find(":response", pos);
    size_t b2 = lower.find("<response", pos);
    size_t hit = std::string::npos;
    if (b != std::string::npos && b2 != std::string::npos)
      hit = std::min(b, b2);
    else if (b != std::string::npos)
      hit = b;
    else if (b2 != std::string::npos)
      hit = b2;
    else
      break;

    // Skip responsedescription
    if (hit + 9 < lower.size() && lower.compare(hit, 20, ":responsedescription") == 0) {
      pos = hit + 1;
      continue;
    }
    if (lower.compare(hit, 19, "<responsedescription") == 0) {
      pos = hit + 1;
      continue;
    }

    size_t tagStart = xml.rfind('<', hit);
    if (tagStart == std::string::npos) {
      pos = hit + 1;
      continue;
    }
    // Must be an opening <...response...>
    if (tagStart + 1 < xml.size() && xml[tagStart + 1] == '/') {
      pos = hit + 1;
      continue;
    }

    size_t gt = xml.find('>', tagStart);
    if (gt == std::string::npos) break;

    // Find closing </...response>
    size_t search = gt + 1;
    size_t end = std::string::npos;
    while (search < xml.size()) {
      size_t c = lower.find("</", search);
      if (c == std::string::npos) break;
      size_t cg = xml.find('>', c);
      if (cg == std::string::npos) break;
      std::string ct = lower.substr(c, cg - c + 1);
      if (ct.find(":response>") != std::string::npos || ct.find("</response>") != std::string::npos) {
        // not responsedescription
        if (ct.find("responsedescription") == std::string::npos) {
          end = cg + 1;
          break;
        }
      }
      search = c + 2;
    }
    if (end == std::string::npos) break;
    parts.push_back(xml.substr(tagStart, end - tagStart));
    pos = end;
  }
  return parts;
}

std::wstring ToIcalRange(const std::wstring& iso) {
  std::wstring out;
  for (wchar_t c : iso) {
    if (c != L'-' && c != L':') out += c;
  }
  return out;
}

bool HttpOk(int status) { return status >= 200 && status < 300; }

const char* kPropfindCalendar =
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
    "<d:propfind xmlns:d=\"DAV:\" xmlns:c=\"urn:ietf:params:xml:ns:caldav\" "
    "xmlns:cs=\"http://calendarserver.org/ns/\">"
    "<d:prop>"
    "<d:displayname/><d:resourcetype/><d:current-user-principal/>"
    "<c:calendar-home-set/><c:supported-calendar-component-set/>"
    "<cs:getctag/>"
    "</d:prop></d:propfind>";

struct CalendarCandidate {
  std::wstring url;
  std::wstring displayName;
};

std::vector<CalendarCandidate> FindCalendarsInPropfind(const std::wstring& baseUrl,
                                                       const std::string& body) {
  std::vector<CalendarCandidate> out;
  for (const auto& resp : SplitResponses(body)) {
    if (!LooksLikeCalendar(resp)) continue;
    std::wstring href = ExtractTag(resp, "href");
    if (href.empty()) continue;
    CalendarCandidate c;
    c.url = EnsureSlash(JoinUrl(baseUrl, href));
    c.displayName = ExtractTag(resp, "displayname");
    if (c.displayName.empty()) c.displayName = L"Calendario";
    // Prefer collections that support VEVENT
    std::string lower = ToLowerAscii(resp);
    if (lower.find("vevent") != std::string::npos ||
        lower.find("supported-calendar-component-set") == std::string::npos) {
      out.push_back(std::move(c));
    }
  }
  return out;
}

std::wstring ExtractHrefFromTagBlock(const std::string& xml, const std::string& localName) {
  // Find <localName>...</localName> then href inside
  std::string utf = ExtractTagUtf8(xml, localName);
  // ExtractTagUtf8 returns text; for calendar-home-set the href is nested as child element,
  // so text-only extract may miss it. Search the raw block instead.
  std::string lower = ToLowerAscii(xml);
  std::string needle = ":" + ToLowerAscii(localName);
  size_t hit = lower.find(needle);
  if (hit == std::string::npos) hit = lower.find("<" + ToLowerAscii(localName));
  if (hit == std::string::npos) return {};
  size_t tagStart = xml.rfind('<', hit);
  size_t gt = xml.find('>', tagStart);
  if (gt == std::string::npos) return {};
  size_t close = lower.find("</", gt);
  // find proper close
  size_t search = gt + 1;
  size_t end = std::string::npos;
  while (search < xml.size()) {
    size_t c = lower.find("</", search);
    if (c == std::string::npos) break;
    size_t cg = xml.find('>', c);
    std::string ct = lower.substr(c, cg - c + 1);
    if (ct.find(ToLowerAscii(localName) + ">") != std::string::npos) {
      end = c;
      break;
    }
    search = c + 2;
  }
  if (end == std::string::npos) return {};
  std::string block = xml.substr(gt + 1, end - (gt + 1));
  return ExtractTag(block, "href");
}

std::vector<CalendarEvent> ParseEventsFromMultistatus(const std::string& body,
                                                      const std::wstring& calendarUrl) {
  std::vector<CalendarEvent> events;
  for (const auto& resp : SplitResponses(body)) {
    std::wstring href = ExtractTag(resp, "href");
    std::wstring etag = ExtractTag(resp, "getetag");
    std::string calData = ExtractTagUtf8(resp, "calendar-data");
    if (calData.empty()) continue;
    // Trim whitespace
    while (!calData.empty() && (calData.front() == ' ' || calData.front() == '\n' ||
                                calData.front() == '\r' || calData.front() == '\t'))
      calData.erase(calData.begin());
    auto parsed = ParseIcalEvents(calData);
    for (auto& ev : parsed) {
      ev.href = JoinUrl(calendarUrl, href);
      ev.etag = etag;
      events.push_back(std::move(ev));
    }
  }
  return events;
}

std::vector<CalendarEvent> ListViaPropfindGet(const ConnectionConfig& cfg) {
  std::vector<CalendarEvent> events;
  const std::string propfind =
      "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
      "<d:propfind xmlns:d=\"DAV:\">"
      "<d:prop><d:getetag/><d:getcontenttype/><d:resourcetype/></d:prop>"
      "</d:propfind>";
  auto list = AuthHttpRequest(cfg, cfg.calendarUrl, L"PROPFIND", propfind,
                          L"application/xml; charset=utf-8", L"1");
  if (!HttpOk(list.status)) return events;

  for (const auto& resp : SplitResponses(list.body)) {
    std::wstring href = ExtractTag(resp, "href");
    if (href.empty()) continue;
    std::string lower = ToLowerAscii(resp);
    // Skip collections
    if (lower.find("<d:collection") != std::string::npos ||
        lower.find(":collection") != std::string::npos)
      continue;
    std::wstring full = JoinUrl(cfg.calendarUrl, href);
    std::wstring fullLower = full;
    for (auto& c : fullLower) c = towlower(c);
    std::string ctype = ToLowerAscii(ExtractTagUtf8(resp, "getcontenttype"));
    bool looksIcs = fullLower.find(L".ics") != std::wstring::npos ||
                    ctype.find("text/calendar") != std::string::npos ||
                    ctype.find("calendar") != std::string::npos;
    if (!looksIcs) continue;

    if (full.empty()) continue;
    auto get = AuthHttpRequest(cfg, full, L"GET", {}, L"");
    if (!HttpOk(get.status) || get.body.empty()) continue;
    auto parsed = ParseIcalEvents(get.body);
    for (auto& ev : parsed) {
      ev.href = full;
      ev.etag = ExtractTag(resp, "getetag");
      events.push_back(std::move(ev));
    }
  }
  return events;
}

std::vector<CalendarTask> ParseTodosFromMultistatus(const std::string& body,
                                                    const std::wstring& calendarUrl) {
  std::vector<CalendarTask> tasks;
  for (const auto& resp : SplitResponses(body)) {
    std::wstring href = ExtractTag(resp, "href");
    std::wstring etag = ExtractTag(resp, "getetag");
    std::string calData = ExtractTagUtf8(resp, "calendar-data");
    if (calData.empty()) continue;
    while (!calData.empty() && (calData.front() == ' ' || calData.front() == '\n' ||
                                calData.front() == '\r' || calData.front() == '\t'))
      calData.erase(calData.begin());
    auto parsed = ParseIcalTodos(calData);
    for (auto& t : parsed) {
      t.href = JoinUrl(calendarUrl, href);
      t.etag = etag;
      tasks.push_back(std::move(t));
    }
  }
  return tasks;
}

std::vector<CalendarTask> ListTodosViaPropfindGet(const ConnectionConfig& cfg) {
  std::vector<CalendarTask> tasks;
  const std::string propfind =
      "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
      "<d:propfind xmlns:d=\"DAV:\">"
      "<d:prop><d:getetag/><d:getcontenttype/><d:resourcetype/></d:prop>"
      "</d:propfind>";
  auto list = AuthHttpRequest(cfg, cfg.calendarUrl, L"PROPFIND", propfind,
                          L"application/xml; charset=utf-8", L"1");
  if (!HttpOk(list.status)) return tasks;

  for (const auto& resp : SplitResponses(list.body)) {
    std::wstring href = ExtractTag(resp, "href");
    if (href.empty()) continue;
    std::string lower = ToLowerAscii(resp);
    if (lower.find("<d:collection") != std::string::npos ||
        lower.find(":collection") != std::string::npos)
      continue;
    std::wstring full = JoinUrl(cfg.calendarUrl, href);
    std::wstring fullLower = full;
    for (auto& c : fullLower) c = towlower(c);
    std::string ctype = ToLowerAscii(ExtractTagUtf8(resp, "getcontenttype"));
    bool looksIcs = fullLower.find(L".ics") != std::wstring::npos ||
                    ctype.find("text/calendar") != std::string::npos ||
                    ctype.find("calendar") != std::string::npos;
    if (!looksIcs) continue;

    if (full.empty()) continue;
    auto get = AuthHttpRequest(cfg, full, L"GET", {}, L"");
    if (!HttpOk(get.status) || get.body.empty()) continue;
    auto parsed = ParseIcalTodos(get.body);
    for (auto& t : parsed) {
      t.href = full;
      t.etag = ExtractTag(resp, "getetag");
      tasks.push_back(std::move(t));
    }
  }
  return tasks;
}

}  // namespace

static bool IsInboxOrOutboxUrl(const std::wstring& url) {
  std::wstring low = url;
  for (auto& ch : low) ch = towlower(ch);
  return low.find(L"inbox") != std::wstring::npos || low.find(L"outbox") != std::wstring::npos;
}

DiscoverResult CalDavClient::DiscoverCalendars(const ConnectionConfig& cfg) {
  DiscoverResult r;
  lastError_.clear();
  std::wstring base = cfg.serverUrl;
  while (!base.empty() && (base.back() == L'/' || iswspace(base.back()))) base.pop_back();
  if (base.empty()) {
    r.error = L"Indique la URL del servidor CalDAV.";
    lastError_ = r.error;
    return r;
  }

  std::wstring startUrl = EnsureSlash(base);

  auto probe = AuthHttpRequest(cfg, startUrl, L"PROPFIND", kPropfindCalendar,
                               L"application/xml; charset=utf-8", L"0");
  if (probe.status == 0) {
    r.error = probe.error.empty() ? L"Sin respuesta del servidor." : probe.error;
    lastError_ = r.error;
    return r;
  }
  if (probe.status == 401 || probe.status == 403) {
    r.error = L"Autenticación rechazada (HTTP " + std::to_wstring(probe.status) +
              L"). Compruebe usuario y contraseña (en algunos servidores hace falta una "
              L"contraseña de aplicación).";
    lastError_ = r.error;
    return r;
  }

  if (HttpOk(probe.status) && LooksLikeCalendar(probe.body)) {
    DiscoveredCalendar one;
    one.url = startUrl;
    one.displayName = ExtractTag(probe.body, "displayname");
    if (one.displayName.empty()) one.displayName = L"Calendario";
    r.ok = true;
    r.calendars.push_back(std::move(one));
    return r;
  }

  // 2) Follow calendar-home-set / current-user-principal if present
  std::vector<std::wstring> toScan;
  toScan.push_back(startUrl);

  if (HttpOk(probe.status)) {
    std::wstring home = ExtractHrefFromTagBlock(probe.body, "calendar-home-set");
    std::wstring principal = ExtractHrefFromTagBlock(probe.body, "current-user-principal");
    if (!home.empty()) {
      std::wstring joined = JoinUrl(startUrl, home);
      if (!joined.empty()) toScan.push_back(EnsureSlash(joined));
    }
    if (!principal.empty()) {
      std::wstring pUrl = EnsureSlash(JoinUrl(startUrl, principal));
      if (!pUrl.empty()) {
        auto p = AuthHttpRequest(cfg, pUrl, L"PROPFIND", kPropfindCalendar,
                                 L"application/xml; charset=utf-8", L"0");
        if (HttpOk(p.status)) {
          std::wstring home2 = ExtractHrefFromTagBlock(p.body, "calendar-home-set");
          if (!home2.empty()) {
            std::wstring joined = JoinUrl(pUrl, home2);
            if (!joined.empty()) toScan.push_back(EnsureSlash(joined));
          }
        }
        toScan.push_back(pUrl);
      }
    }
  }

  // Also try common well-known / path variants
  UrlParts parts;
  if (ParseUrl(startUrl, parts)) {
    std::wstring root = (parts.https ? L"https://" : L"http://") + parts.host;
    if ((parts.https && parts.port != 443) || (!parts.https && parts.port != 80))
      root += L":" + std::to_wstring(parts.port);
    toScan.push_back(root + L"/.well-known/caldav");
    // Nextcloud-style
    if (parts.path.find(L"/remote.php/") == std::wstring::npos) {
      toScan.push_back(EnsureSlash(root + L"/remote.php/dav/calendars/" + cfg.username));
      toScan.push_back(EnsureSlash(root + L"/remote.php/dav"));
    }
  }

  std::vector<CalendarCandidate> found;
  for (const auto& url : toScan) {
    if (url.empty()) continue;
    auto depth1 = AuthHttpRequest(cfg, url, L"PROPFIND", kPropfindCalendar,
                                  L"application/xml; charset=utf-8", L"1");
    if (!HttpOk(depth1.status) && depth1.status != 207) continue;
    auto cals = FindCalendarsInPropfind(url, depth1.body);
    for (auto& c : cals) found.push_back(std::move(c));

    // Also if URL itself is calendar
    auto depth0 = AuthHttpRequest(cfg, url, L"PROPFIND", kPropfindCalendar,
                                  L"application/xml; charset=utf-8", L"0");
    if (HttpOk(depth0.status) && LooksLikeCalendar(depth0.body)) {
      CalendarCandidate self;
      self.url = EnsureSlash(url);
      self.displayName = ExtractTag(depth0.body, "displayname");
      if (self.displayName.empty()) self.displayName = L"Calendario";
      found.push_back(std::move(self));
    }
  }

  // Deduplicate by URL
  std::vector<CalendarCandidate> unique;
  for (auto& c : found) {
    bool dup = false;
    for (auto& u : unique) {
      if (u.url == c.url) {
        dup = true;
        break;
      }
    }
    if (!dup) unique.push_back(std::move(c));
  }

  for (auto& c : unique) {
    if (IsInboxOrOutboxUrl(c.url)) continue;
    DiscoveredCalendar d;
    d.url = c.url;
    d.displayName = c.displayName;
    r.calendars.push_back(std::move(d));
  }

  if (!r.calendars.empty()) {
    r.ok = true;
    return r;
  }

  if (HttpOk(probe.status)) {
    DiscoveredCalendar one;
    one.url = startUrl;
    one.displayName = ExtractTag(probe.body, "displayname");
    if (one.displayName.empty()) one.displayName = L"Calendario (URL indicada)";
    r.ok = true;
    r.calendars.push_back(std::move(one));
    r.warning =
        L"Aviso: no se detectó un calendario CalDAV explícito; se usará la URL indicada. "
        L"Si no ve eventos, use la URL completa de la colección (…/calendars/usuario/nombre/).";
    lastError_ = r.warning;
    return r;
  }

  r.error = L"No se encontraron calendarios en el servidor CalDAV (HTTP " +
            std::to_wstring(probe.status) +
            L"). Pruebe la URL completa de la colección del calendario.";
  lastError_ = r.error;
  return r;
}

ConnectResult CalDavClient::Connect(const ConnectionConfig& cfg) {
  ConnectResult r;
  auto discovered = DiscoverCalendars(cfg);
  if (!discovered.ok) {
    r.error = discovered.error;
    return r;
  }
  const DiscoveredCalendar* pick = &discovered.calendars[0];
  for (const auto& c : discovered.calendars) {
    pick = &c;
    if (c.displayName.find(L"Personal") != std::wstring::npos ||
        c.displayName.find(L"personal") != std::wstring::npos ||
        c.displayName.find(L"Default") != std::wstring::npos ||
        c.displayName.find(L"Casa") != std::wstring::npos)
      break;
  }
  r.ok = true;
  r.calendarUrl = pick->url;
  r.calendarDisplayName = pick->displayName;
  return r;
}

std::vector<CalendarEvent> CalDavClient::ListEvents(const ConnectionConfig& cfg,
                                                    const std::wstring& startIso,
                                                    const std::wstring& endIso) {
  std::vector<CalendarEvent> events;
  lastError_.clear();

  std::string start = WideToUtf8(ToIcalRange(startIso));
  std::string end = WideToUtf8(ToIcalRange(endIso));

  auto doReport = [&](bool withRange) -> HttpResult {
    std::string report =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
        "<c:calendar-query xmlns:d=\"DAV:\" xmlns:c=\"urn:ietf:params:xml:ns:caldav\">"
        "<d:prop><d:getetag/><c:calendar-data/></d:prop>"
        "<c:filter><c:comp-filter name=\"VCALENDAR\">"
        "<c:comp-filter name=\"VEVENT\">";
    if (withRange) {
      report += "<c:time-range start=\"" + XmlEscape(start) + "\" end=\"" + XmlEscape(end) +
                "\"/>";
    }
    report += "</c:comp-filter></c:comp-filter></c:filter></c:calendar-query>";
    return AuthHttpRequest(cfg, cfg.calendarUrl, L"REPORT", report,
                       L"application/xml; charset=utf-8", L"1");
  };

  // A) calendar-query with time-range
  auto res = doReport(true);
  if (HttpOk(res.status)) {
    events = ParseEventsFromMultistatus(res.body, cfg.calendarUrl);
  }

  // B) calendar-query without time-range (some servers filter incorrectly)
  if (events.empty()) {
    auto res2 = doReport(false);
    if (HttpOk(res2.status)) {
      events = ParseEventsFromMultistatus(res2.body, cfg.calendarUrl);
      // Still apply client-side range filter loosely (± keep all if parse range fails)
    } else if (!HttpOk(res.status)) {
      lastError_ = L"Error al listar eventos (REPORT HTTP " + std::to_wstring(res2.status) +
                   L", antes " + std::to_wstring(res.status) + L"). URL: " + cfg.calendarUrl;
    }
  }

  // C) calendar-multiget via PROPFIND + GET fallback
  if (events.empty()) {
    events = ListViaPropfindGet(cfg);
  }

  if (events.empty() && lastError_.empty()) {
    lastError_ =
        L"Conectado a «" + cfg.calendarUrl +
        L"» pero no se obtuvieron eventos. Compruebe que la URL sea la del calendario "
        L"(colección), no solo el servidor, y pulse Actualizar. "
        L"También puede ampliar el rango o crear un evento de prueba.";
  }

  std::sort(events.begin(), events.end(),
            [](const CalendarEvent& a, const CalendarEvent& b) { return a.startIso < b.startIso; });
  return events;
}

CalendarEvent CalDavClient::PutEvent(const ConnectionConfig& cfg, const CalendarEvent& input) {
  CalendarEvent ev = input;
  if (ev.uid.empty()) ev.uid = NewUid();
  std::wstring filename = ev.uid;
  for (auto& c : filename) {
    if (!(iswalnum(c) || c == L'-' || c == L'_' || c == L'@' || c == L'.')) c = L'_';
  }
  filename += L".ics";
  ev.href = cfg.calendarUrl;
  if (!ev.href.empty() && ev.href.back() != L'/') ev.href += L'/';
  ev.href += filename;

  std::string body = WideToUtf8(BuildIcal(ev));
  auto res = AuthHttpRequest(cfg, ev.href, L"PUT", body,
                         L"text/calendar; charset=utf-8");
  if (res.status < 200 || res.status >= 300) {
    lastError_ = L"Error al crear evento (HTTP " + std::to_wstring(res.status) + L").";
    throw std::runtime_error(WideToUtf8(lastError_));
  }
  ev.etag = res.etag;
  return ev;
}

void CalDavClient::UpdateEvent(const ConnectionConfig& cfg, const CalendarEvent& input) {
  std::string body = WideToUtf8(BuildIcal(input));
  auto res = AuthHttpRequest(cfg, input.href, L"PUT", body,
                         L"text/calendar; charset=utf-8", L"",
                         input.etag.empty() ? L"*" : input.etag);
  if (res.status < 200 || res.status >= 300) {
    lastError_ = L"Error al actualizar evento (HTTP " + std::to_wstring(res.status) + L").";
    throw std::runtime_error(WideToUtf8(lastError_));
  }
}

void CalDavClient::RemoveEvent(const ConnectionConfig& cfg, const CalendarEvent& ev) {
  auto res = AuthHttpRequest(cfg, ev.href, L"DELETE", {}, L"", L"",
                         ev.etag.empty() ? L"" : ev.etag);
  if (res.status < 200 || res.status >= 300) {
    lastError_ = L"Error al eliminar evento (HTTP " + std::to_wstring(res.status) + L").";
    throw std::runtime_error(WideToUtf8(lastError_));
  }
}

std::vector<CalendarTask> CalDavClient::ListTasks(const ConnectionConfig& cfg) {
  std::vector<CalendarTask> tasks;
  lastError_.clear();

  const std::string report =
      "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
      "<c:calendar-query xmlns:d=\"DAV:\" xmlns:c=\"urn:ietf:params:xml:ns:caldav\">"
      "<d:prop><d:getetag/><c:calendar-data/></d:prop>"
      "<c:filter><c:comp-filter name=\"VCALENDAR\">"
      "<c:comp-filter name=\"VTODO\"/>"
      "</c:comp-filter></c:filter></c:calendar-query>";

  auto res = AuthHttpRequest(cfg, cfg.calendarUrl, L"REPORT", report,
                         L"application/xml; charset=utf-8", L"1");
  if (HttpOk(res.status)) {
    tasks = ParseTodosFromMultistatus(res.body, cfg.calendarUrl);
  }

  if (tasks.empty()) {
    tasks = ListTodosViaPropfindGet(cfg);
    if (tasks.empty() && !HttpOk(res.status)) {
      lastError_ = L"Error al listar tareas (REPORT HTTP " + std::to_wstring(res.status) +
                   L"). URL: " + cfg.calendarUrl;
    }
  }

  std::sort(tasks.begin(), tasks.end(), [](const CalendarTask& a, const CalendarTask& b) {
    if (a.IsCompleted() != b.IsCompleted()) return !a.IsCompleted();
    return a.dueIso < b.dueIso;
  });
  return tasks;
}

CalendarTask CalDavClient::PutTask(const ConnectionConfig& cfg, const CalendarTask& input) {
  CalendarTask task = input;
  if (task.uid.empty()) task.uid = NewUid();
  std::wstring filename = task.uid;
  for (auto& c : filename) {
    if (!(iswalnum(c) || c == L'-' || c == L'_' || c == L'@' || c == L'.')) c = L'_';
  }
  filename += L".ics";
  task.href = cfg.calendarUrl;
  if (!task.href.empty() && task.href.back() != L'/') task.href += L'/';
  task.href += filename;

  std::string body = WideToUtf8(BuildIcalTodo(task));
  auto res = AuthHttpRequest(cfg, task.href, L"PUT", body,
                         L"text/calendar; charset=utf-8");
  if (res.status < 200 || res.status >= 300) {
    lastError_ = L"Error al crear tarea (HTTP " + std::to_wstring(res.status) + L").";
    throw std::runtime_error(WideToUtf8(lastError_));
  }
  task.etag = res.etag;
  return task;
}

void CalDavClient::UpdateTask(const ConnectionConfig& cfg, const CalendarTask& input) {
  std::string body = WideToUtf8(BuildIcalTodo(input));
  auto res = AuthHttpRequest(cfg, input.href, L"PUT", body,
                         L"text/calendar; charset=utf-8", L"",
                         input.etag.empty() ? L"*" : input.etag);
  if (res.status < 200 || res.status >= 300) {
    lastError_ = L"Error al actualizar tarea (HTTP " + std::to_wstring(res.status) + L").";
    throw std::runtime_error(WideToUtf8(lastError_));
  }
}

void CalDavClient::RemoveTask(const ConnectionConfig& cfg, const CalendarTask& task) {
  auto res = AuthHttpRequest(cfg, task.href, L"DELETE", {}, L"", L"",
                         task.etag.empty() ? L"" : task.etag);
  if (res.status < 200 || res.status >= 300) {
    lastError_ = L"Error al eliminar tarea (HTTP " + std::to_wstring(res.status) + L").";
    throw std::runtime_error(WideToUtf8(lastError_));
  }
}
