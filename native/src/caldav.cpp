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

  HINTERNET hSession = WinHttpOpen(L"ClienteCalDAV/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                   WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
  if (!hSession) {
    result.error = L"No se pudo iniciar WinHTTP.";
    return result;
  }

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

std::wstring JoinUrl(const std::wstring& base, const std::wstring& rel) {
  if (rel.find(L"http://") == 0 || rel.find(L"https://") == 0) return rel;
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

std::wstring ExtractTag(const std::string& xml, const std::string& localName) {
  // Find <...:localName...>value</...:localName> or <localName...>
  std::string openPat = ":" + localName;
  size_t pos = 0;
  while ((pos = xml.find(openPat, pos)) != std::string::npos) {
    size_t tagStart = xml.rfind('<', pos);
    size_t gt = xml.find('>', pos);
    if (tagStart == std::string::npos || gt == std::string::npos) {
      pos += openPat.size();
      continue;
    }
    if (xml[gt - 1] == '/') {
      pos = gt + 1;
      continue;
    }
    size_t close = xml.find("</", gt + 1);
    if (close == std::string::npos) break;
    size_t closeEnd = xml.find('>', close);
    std::string inner = xml.substr(gt + 1, close - (gt + 1));
    // Unescape basic entities
    std::string un;
    for (size_t i = 0; i < inner.size(); ++i) {
      if (inner[i] == '&') {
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
        } else
          un += inner[i];
      } else
        un += inner[i];
    }
    return Utf8ToWide(un);
  }
  // Try without namespace
  std::string bare = "<" + localName;
  pos = xml.find(bare);
  if (pos != std::string::npos) {
    size_t gt = xml.find('>', pos);
    size_t close = xml.find("</" + localName, gt);
    if (gt != std::string::npos && close != std::string::npos)
      return Utf8ToWide(xml.substr(gt + 1, close - (gt + 1)));
  }
  return {};
}

std::vector<std::string> SplitResponses(const std::string& xml) {
  std::vector<std::string> parts;
  size_t pos = 0;
  while (true) {
    size_t b = xml.find(":response", pos);
    if (b == std::string::npos) {
      b = xml.find("<response", pos);
      if (b == std::string::npos) break;
    } else {
      b = xml.rfind('<', b);
    }
    size_t gt = xml.find('>', b);
    if (gt == std::string::npos) break;
    // find matching end
    size_t e = xml.find(":response>", gt);
    size_t e2 = xml.find("</response>", gt);
    size_t end = std::string::npos;
    if (e != std::string::npos && (e2 == std::string::npos || e < e2))
      end = e + 10;
    else if (e2 != std::string::npos)
      end = e2 + 11;
    if (end == std::string::npos) break;
    parts.push_back(xml.substr(b, end - b));
    pos = end;
  }
  return parts;
}

std::wstring ToIcalRange(const std::wstring& iso) {
  // 2024-01-15T13:00:00Z -> 20240115T130000Z
  std::wstring out;
  for (wchar_t c : iso) {
    if (c != L'-' && c != L':') out += c;
  }
  return out;
}

}  // namespace

ConnectResult CalDavClient::Connect(const ConnectionConfig& cfg) {
  ConnectResult r;
  std::wstring base = cfg.serverUrl;
  while (!base.empty() && base.back() == L'/') base.pop_back();

  // PROPFIND Depth:1 looking for calendars
  const std::string propfind =
      "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
      "<d:propfind xmlns:d=\"DAV:\" xmlns:c=\"urn:ietf:params:xml:ns:caldav\">"
      "<d:prop><d:displayname/><d:resourcetype/><c:calendar-home-set/>"
      "<c:supported-calendar-component-set/></d:prop></d:propfind>";

  auto home = HttpRequest(base + L"/", L"PROPFIND", cfg.username, cfg.password, propfind,
                          L"application/xml; charset=utf-8", L"0");
  if (home.status == 0) {
    r.error = home.error.empty() ? L"Sin respuesta del servidor." : home.error;
    lastError_ = r.error;
    return r;
  }

  // Also try given URL directly as calendar
  std::wstring calendarUrl = cfg.calendarUrl.empty() ? base : cfg.calendarUrl;
  while (!calendarUrl.empty() && calendarUrl.back() == L'/') calendarUrl.pop_back();
  calendarUrl += L"/";

  auto probe = HttpRequest(calendarUrl, L"PROPFIND", cfg.username, cfg.password, propfind,
                           L"application/xml; charset=utf-8", L"0");
  if (probe.status >= 200 && probe.status < 300) {
    r.ok = true;
    r.calendarUrl = calendarUrl;
    r.calendarDisplayName = ExtractTag(probe.body, "displayname");
    if (r.calendarDisplayName.empty()) r.calendarDisplayName = L"Calendario";
    return r;
  }

  // Depth 1 listing under base
  auto list = HttpRequest(base + L"/", L"PROPFIND", cfg.username, cfg.password, propfind,
                          L"application/xml; charset=utf-8", L"1");
  if (list.status < 200 || list.status >= 300) {
    r.error = L"No se pudo descubrir el calendario (HTTP " + std::to_wstring(list.status) +
              L"). Compruebe URL, usuario y contraseña.";
    lastError_ = r.error;
    return r;
  }

  auto responses = SplitResponses(list.body);
  for (const auto& resp : responses) {
    if (resp.find("calendar") == std::string::npos) continue;
    std::wstring href = ExtractTag(resp, "href");
    if (href.empty()) continue;
    r.ok = true;
    r.calendarUrl = JoinUrl(base + L"/", href);
    if (!r.calendarUrl.empty() && r.calendarUrl.back() != L'/') r.calendarUrl += L'/';
    r.calendarDisplayName = ExtractTag(resp, "displayname");
    if (r.calendarDisplayName.empty()) r.calendarDisplayName = L"Calendario";
    return r;
  }

  r.error = L"No se encontraron calendarios en el servidor CalDAV.";
  lastError_ = r.error;
  return r;
}

std::vector<CalendarEvent> CalDavClient::ListEvents(const ConnectionConfig& cfg,
                                                    const std::wstring& startIso,
                                                    const std::wstring& endIso) {
  std::vector<CalendarEvent> events;
  std::string start = WideToUtf8(ToIcalRange(startIso));
  std::string end = WideToUtf8(ToIcalRange(endIso));
  std::string report =
      "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
      "<c:calendar-query xmlns:d=\"DAV:\" xmlns:c=\"urn:ietf:params:xml:ns:caldav\">"
      "<d:prop><d:getetag/><c:calendar-data/></d:prop>"
      "<c:filter><c:comp-filter name=\"VCALENDAR\">"
      "<c:comp-filter name=\"VEVENT\">"
      "<c:time-range start=\"" +
      XmlEscape(start) + "\" end=\"" + XmlEscape(end) +
      "\"/>"
      "</c:comp-filter></c:comp-filter></c:filter>"
      "</c:calendar-query>";

  auto res = HttpRequest(cfg.calendarUrl, L"REPORT", cfg.username, cfg.password, report,
                         L"application/xml; charset=utf-8", L"1");
  if (res.status < 200 || res.status >= 300) {
    lastError_ = L"Error al listar eventos (HTTP " + std::to_wstring(res.status) + L").";
    if (!res.error.empty()) lastError_ = res.error;
    return events;
  }

  for (const auto& resp : SplitResponses(res.body)) {
    std::wstring href = ExtractTag(resp, "href");
    std::wstring etag = ExtractTag(resp, "getetag");
    std::wstring calData = ExtractTag(resp, "calendar-data");
    if (calData.empty()) continue;
    auto parsed = ParseIcalEvents(WideToUtf8(calData));
    for (auto& ev : parsed) {
      ev.href = JoinUrl(cfg.calendarUrl, href);
      ev.etag = etag;
      events.push_back(std::move(ev));
    }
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
  auto res = HttpRequest(ev.href, L"PUT", cfg.username, cfg.password, body,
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
  auto res = HttpRequest(input.href, L"PUT", cfg.username, cfg.password, body,
                         L"text/calendar; charset=utf-8", L"",
                         input.etag.empty() ? L"*" : input.etag);
  if (res.status < 200 || res.status >= 300) {
    lastError_ = L"Error al actualizar evento (HTTP " + std::to_wstring(res.status) + L").";
    throw std::runtime_error(WideToUtf8(lastError_));
  }
}

void CalDavClient::RemoveEvent(const ConnectionConfig& cfg, const CalendarEvent& ev) {
  auto res = HttpRequest(ev.href, L"DELETE", cfg.username, cfg.password, {}, L"", L"",
                         ev.etag.empty() ? L"" : ev.etag);
  if (res.status < 200 || res.status >= 300) {
    lastError_ = L"Error al eliminar evento (HTTP " + std::to_wstring(res.status) + L").";
    throw std::runtime_error(WideToUtf8(lastError_));
  }
}
