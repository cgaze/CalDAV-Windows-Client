#include "ical.h"

#include <cctype>
#include <cstring>
#include <cwctype>
#include <random>
#include <sstream>
#include <string>
#include <windows.h>

std::wstring Utf8ToWide(const std::string& s) {
  if (s.empty()) return {};
  int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
  std::wstring out(n, 0);
  MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), out.data(), n);
  return out;
}

std::string WideToUtf8(const std::wstring& s) {
  if (s.empty()) return {};
  int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0, nullptr, nullptr);
  std::string out(n, 0);
  WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), out.data(), n, nullptr, nullptr);
  return out;
}

static std::wstring Pad2(int n) {
  wchar_t buf[8];
  swprintf(buf, 8, L"%02d", n);
  return buf;
}

std::wstring NewUid() {
  static std::mt19937_64 rng{std::random_device{}()};
  std::uniform_int_distribution<uint64_t> dist;
  wchar_t buf[80];
  swprintf(buf, 80, L"%016llx-%016llx@cliente-caldav",
           (unsigned long long)dist(rng), (unsigned long long)dist(rng));
  return buf;
}

static bool ParseIso(const std::wstring& iso, SYSTEMTIME& st, bool& hasTime) {
  ZeroMemory(&st, sizeof(st));
  hasTime = false;
  // Accept YYYY-MM-DDTHH:MM:SSZ or YYYY-MM-DDTHH:MM or YYYY-MM-DD
  unsigned y = 0, m = 0, d = 0, hh = 0, mi = 0, se = 0;
  if (swscanf(iso.c_str(), L"%u-%u-%uT%u:%u:%u", &y, &m, &d, &hh, &mi, &se) >= 3) {
    st.wYear = (WORD)y;
    st.wMonth = (WORD)m;
    st.wDay = (WORD)d;
    if (iso.find(L'T') != std::wstring::npos) {
      hasTime = true;
      st.wHour = (WORD)hh;
      st.wMinute = (WORD)mi;
      st.wSecond = (WORD)se;
    }
    return y >= 1970 && m >= 1 && m <= 12 && d >= 1 && d <= 31;
  }
  return false;
}

std::wstring ToIcalUtc(const std::wstring& iso, bool allDay) {
  SYSTEMTIME st{};
  bool hasTime = false;
  if (!ParseIso(iso, st, hasTime)) return L"";
  if (allDay || !hasTime) {
    return std::to_wstring(st.wYear) + Pad2(st.wMonth) + Pad2(st.wDay);
  }
  // Treat parsed time as UTC if Z present, else as local → convert to UTC
  FILETIME ftLocal{}, ftUtc{};
  if (iso.find(L'Z') != std::wstring::npos || iso.find(L'+') != std::wstring::npos) {
    SystemTimeToFileTime(&st, &ftUtc);
  } else {
    SystemTimeToFileTime(&st, &ftLocal);
    LocalFileTimeToFileTime(&ftLocal, &ftUtc);
  }
  SYSTEMTIME utc{};
  FileTimeToSystemTime(&ftUtc, &utc);
  return std::to_wstring(utc.wYear) + Pad2(utc.wMonth) + Pad2(utc.wDay) + L"T" +
         Pad2(utc.wHour) + Pad2(utc.wMinute) + Pad2(utc.wSecond) + L"Z";
}

static std::wstring EscapeText(const std::wstring& v) {
  std::wstring out;
  out.reserve(v.size());
  for (wchar_t c : v) {
    if (c == L'\\') out += L"\\\\";
    else if (c == L';') out += L"\\;";
    else if (c == L',') out += L"\\,";
    else if (c == L'\n') out += L"\\n";
    else out += c;
  }
  return out;
}

static std::wstring UnescapeText(const std::wstring& v) {
  std::wstring out;
  out.reserve(v.size());
  for (size_t i = 0; i < v.size(); ++i) {
    if (v[i] == L'\\' && i + 1 < v.size()) {
      wchar_t n = v[++i];
      if (n == L'n' || n == L'N') out += L'\n';
      else out += n;
    } else {
      out += v[i];
    }
  }
  return out;
}

static int HexNibble(unsigned char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  return -1;
}

static std::string UrlDecodeUtf8(const std::string& in) {
  std::string out;
  out.reserve(in.size());
  for (size_t i = 0; i < in.size(); ++i) {
    if (in[i] == '%' && i + 2 < in.size()) {
      const int hi = HexNibble((unsigned char)in[i + 1]);
      const int lo = HexNibble((unsigned char)in[i + 2]);
      if (hi >= 0 && lo >= 0) {
        out.push_back((char)((hi << 4) | lo));
        i += 2;
        continue;
      }
    }
    if (in[i] == '+')
      out.push_back(' ');
    else
      out.push_back(in[i]);
  }
  return out;
}

static bool StartsWithI(const std::string& s, const char* prefix) {
  for (size_t i = 0; prefix[i]; ++i) {
    if (i >= s.size()) return false;
    const unsigned char a = (unsigned char)s[i];
    const unsigned char b = (unsigned char)prefix[i];
    if (tolower(a) != tolower(b)) return false;
  }
  return true;
}

static bool IsHtmlPayload(const std::string& media) {
  // media like "text/html" or "text/html;charset=utf-8"
  return StartsWithI(media, "text/html");
}

/** If DESCRIPTION is a data:/text/html,percent-encoded blob, return payload + true. */
static bool ExtractHtmlDescriptionPayload(const std::string& raw, std::string& htmlOut) {
  std::string s = raw;
  while (!s.empty() && isspace((unsigned char)s.front())) s.erase(s.begin());
  size_t comma = std::string::npos;
  std::string media;
  if (StartsWithI(s, "data:")) {
    comma = s.find(',');
    if (comma == std::string::npos) return false;
    media = s.substr(5, comma - 5);
  } else if (StartsWithI(s, "text/html")) {
    comma = s.find(',');
    if (comma == std::string::npos) return false;
    media = s.substr(0, comma);
  } else {
    return false;
  }
  if (!IsHtmlPayload(media)) return false;
  htmlOut = UrlDecodeUtf8(s.substr(comma + 1));
  return true;
}

static void AppendDecodedEntity(std::wstring& out, const std::wstring& name) {
  if (name.empty()) return;
  if (name[0] == L'#') {
    unsigned long cp = 0;
    if (name.size() >= 2 && (name[1] == L'x' || name[1] == L'X')) {
      try {
        cp = std::stoul(std::wstring(name.begin() + 2, name.end()), nullptr, 16);
      } catch (...) {
        return;
      }
    } else {
      try {
        cp = std::stoul(std::wstring(name.begin() + 1, name.end()), nullptr, 10);
      } catch (...) {
        return;
      }
    }
    if (cp == 0 || cp > 0x10FFFF) return;
    if (cp <= 0xFFFF) {
      out.push_back((wchar_t)cp);
    } else {
      cp -= 0x10000;
      out.push_back((wchar_t)(0xD800 + (cp >> 10)));
      out.push_back((wchar_t)(0xDC00 + (cp & 0x3FF)));
    }
    return;
  }
  std::wstring lower = name;
  for (auto& c : lower) c = (wchar_t)towlower(c);
  if (lower == L"amp")
    out.push_back(L'&');
  else if (lower == L"lt")
    out.push_back(L'<');
  else if (lower == L"gt")
    out.push_back(L'>');
  else if (lower == L"quot")
    out.push_back(L'"');
  else if (lower == L"apos")
    out.push_back(L'\'');
  else if (lower == L"nbsp")
    out.push_back(L' ');
  else {
    out.push_back(L'&');
    out += name;
    out.push_back(L';');
  }
}

static bool TagIsBreak(const std::wstring& tag) {
  static const wchar_t* kBreak[] = {L"br", L"p", L"div", L"tr", L"li", L"h1", L"h2",
                                    L"h3", L"h4", L"h5", L"h6", L"hr", nullptr};
  for (int i = 0; kBreak[i]; ++i) {
    if (_wcsicmp(tag.c_str(), kBreak[i]) == 0) return true;
  }
  return false;
}

static std::wstring HtmlToPlainText(const std::wstring& html) {
  std::wstring out;
  out.reserve(html.size());
  for (size_t i = 0; i < html.size();) {
    if (html[i] == L'<') {
      size_t end = html.find(L'>', i + 1);
      if (end == std::wstring::npos) {
        out.push_back(html[i++]);
        continue;
      }
      std::wstring inner = html.substr(i + 1, end - i - 1);
      i = end + 1;
      size_t p = 0;
      while (p < inner.size() && iswspace(inner[p])) ++p;
      if (p < inner.size() && (inner[p] == L'/' || inner[p] == L'!')) {
        // closing tag or comment/doctype — still break on </p></div>
        if (inner[p] == L'/') {
          ++p;
          while (p < inner.size() && iswspace(inner[p])) ++p;
          size_t t0 = p;
          while (p < inner.size() && iswalnum(inner[p])) ++p;
          std::wstring tag = inner.substr(t0, p - t0);
          if (TagIsBreak(tag) && (out.empty() || out.back() != L'\n')) out.push_back(L'\n');
        }
        continue;
      }
      size_t t0 = p;
      while (p < inner.size() && iswalnum(inner[p])) ++p;
      std::wstring tag = inner.substr(t0, p - t0);
      if (TagIsBreak(tag)) {
        if (out.empty() || out.back() != L'\n') out.push_back(L'\n');
      }
      continue;
    }
    if (html[i] == L'&') {
      size_t semi = html.find(L';', i + 1);
      if (semi != std::wstring::npos && semi - i < 12) {
        AppendDecodedEntity(out, html.substr(i + 1, semi - i - 1));
        i = semi + 1;
        continue;
      }
    }
    out.push_back(html[i++]);
  }
  // Collapse runs of blank lines and trim.
  std::wstring cleaned;
  cleaned.reserve(out.size());
  int nl = 0;
  for (wchar_t c : out) {
    if (c == L'\r') continue;
    if (c == L'\n') {
      if (nl < 2) cleaned.push_back(c);
      ++nl;
      continue;
    }
    nl = 0;
    cleaned.push_back(c);
  }
  while (!cleaned.empty() && (cleaned.front() == L'\n' || cleaned.front() == L' '))
    cleaned.erase(cleaned.begin());
  while (!cleaned.empty() && (cleaned.back() == L'\n' || cleaned.back() == L' '))
    cleaned.pop_back();
  return cleaned;
}

/** Thunderbird/Calendly often store DESCRIPTION as text/html,<url-encoded HTML>. */
static std::wstring NormalizeCalendarDescription(const std::wstring& raw) {
  if (raw.empty()) return raw;
  const std::string utf8 = WideToUtf8(raw);
  std::string html;
  if (!ExtractHtmlDescriptionPayload(utf8, html)) return raw;
  return HtmlToPlainText(Utf8ToWide(html));
}

std::wstring FormatAlarmLabel(const EventAlarm& alarm) {
  wchar_t buf[128]{};
  const int m = alarm.minutesBefore < 0 ? 0 : alarm.minutesBefore;
  if (m == 0) {
    swprintf(buf, 128, L"Al inicio del evento");
  } else if (m % 1440 == 0) {
    int d = m / 1440;
    swprintf(buf, 128, d == 1 ? L"1 día antes" : L"%d días antes", d);
  } else if (m % 60 == 0) {
    int h = m / 60;
    swprintf(buf, 128, h == 1 ? L"1 hora antes" : L"%d horas antes", h);
  } else {
    swprintf(buf, 128, m == 1 ? L"1 min antes" : L"%d min antes", m);
  }
  std::wstring label = buf;
  if (!alarm.description.empty()) label += L" — " + alarm.description;
  return label;
}

std::wstring AlarmToTrigger(const EventAlarm& alarm) {
  int m = alarm.minutesBefore < 0 ? 0 : alarm.minutesBefore;
  wchar_t buf[64]{};
  if (m == 0) {
    return L"PT0S";
  }
  if (m % 1440 == 0) {
    swprintf(buf, 64, L"-P%dD", m / 1440);
  } else if (m % 60 == 0) {
    swprintf(buf, 64, L"-PT%dH", m / 60);
  } else if (m > 60) {
    swprintf(buf, 64, L"-PT%dH%dM", m / 60, m % 60);
  } else {
    swprintf(buf, 64, L"-PT%dM", m);
  }
  return buf;
}

bool TriggerToMinutes(const std::string& triggerIn, int& minutesBefore) {
  std::string t = triggerIn;
  while (!t.empty() && isspace(static_cast<unsigned char>(t.front()))) t.erase(t.begin());
  while (!t.empty() && isspace(static_cast<unsigned char>(t.back()))) t.pop_back();
  for (auto& c : t) c = static_cast<char>(toupper(static_cast<unsigned char>(c)));

  // Absolute DATE-TIME triggers not converted here
  if (t.find('T') != std::string::npos && t.find('P') == std::string::npos) return false;

  bool negative = false;
  size_t i = 0;
  if (!t.empty() && t[0] == '-') {
    negative = true;
    ++i;
  } else if (!t.empty() && t[0] == '+') {
    ++i;
  }
  if (i >= t.size() || t[i] != 'P') return false;
  ++i;

  int days = 0, hours = 0, minutes = 0, seconds = 0;
  bool inTime = false;
  while (i < t.size()) {
    if (t[i] == 'T') {
      inTime = true;
      ++i;
      continue;
    }
    if (!isdigit(static_cast<unsigned char>(t[i]))) return false;
    int val = 0;
    while (i < t.size() && isdigit(static_cast<unsigned char>(t[i]))) {
      val = val * 10 + (t[i] - '0');
      ++i;
    }
    if (i >= t.size()) return false;
    char unit = t[i++];
    if (unit == 'D')
      days = val;
    else if (unit == 'H')
      hours = val;
    else if (unit == 'M') {
      if (inTime)
        minutes = val;
      else
        days += val * 30;  // rare: period months — approximate
    } else if (unit == 'S')
      seconds = val;
    else if (unit == 'W')
      days += val * 7;
    else
      return false;
  }

  int total = days * 1440 + hours * 60 + minutes + (seconds + 59) / 60;
  // iCal relative TRIGGER before start is typically negative
  minutesBefore = negative ? total : (total == 0 ? 0 : -total);
  if (minutesBefore < 0) {
    // After start — store as 0 with note? Keep absolute value as before for display simplicity
    minutesBefore = 0;
  }
  return true;
}

std::wstring BuildIcal(const CalendarEvent& ev) {
  SYSTEMTIME now{};
  GetSystemTime(&now);
  std::wstring stamp = std::to_wstring(now.wYear) + Pad2(now.wMonth) + Pad2(now.wDay) + L"T" +
                       Pad2(now.wHour) + Pad2(now.wMinute) + Pad2(now.wSecond) + L"Z";
  std::wstring dtStart = ToIcalUtc(ev.startIso, ev.allDay);
  std::wstring dtEnd = ToIcalUtc(ev.endIso, ev.allDay);
  std::wstringstream ss;
  ss << L"BEGIN:VCALENDAR\r\n"
     << L"VERSION:2.0\r\n"
     << L"PRODID:-//Cliente CalDAV Nativo//ES\r\n"
     << L"CALSCALE:GREGORIAN\r\n"
     << L"BEGIN:VEVENT\r\n"
     << L"UID:" << ev.uid << L"\r\n"
     << L"DTSTAMP:" << stamp << L"\r\n";
  if (ev.allDay) {
    ss << L"DTSTART;VALUE=DATE:" << dtStart << L"\r\n"
       << L"DTEND;VALUE=DATE:" << dtEnd << L"\r\n";
  } else {
    ss << L"DTSTART:" << dtStart << L"\r\n"
       << L"DTEND:" << dtEnd << L"\r\n";
  }
  ss << L"SUMMARY:" << EscapeText(ev.title) << L"\r\n";
  if (!ev.description.empty())
    ss << L"DESCRIPTION:" << EscapeText(ev.description) << L"\r\n";
  if (!ev.location.empty())
    ss << L"LOCATION:" << EscapeText(ev.location) << L"\r\n";

  for (const auto& alarm : ev.alarms) {
    std::wstring desc = alarm.description.empty() ? ev.title : alarm.description;
    if (desc.empty()) desc = L"Aviso";
    ss << L"BEGIN:VALARM\r\n"
       << L"ACTION:DISPLAY\r\n"
       << L"DESCRIPTION:" << EscapeText(desc) << L"\r\n"
       << L"TRIGGER:" << AlarmToTrigger(alarm) << L"\r\n"
       << L"END:VALARM\r\n";
  }

  ss << L"END:VEVENT\r\n"
     << L"END:VCALENDAR\r\n";
  return ss.str();
}

std::wstring BuildIcalTodo(const CalendarTask& task) {
  SYSTEMTIME now{};
  GetSystemTime(&now);
  std::wstring stamp = std::to_wstring(now.wYear) + Pad2(now.wMonth) + Pad2(now.wDay) + L"T" +
                       Pad2(now.wHour) + Pad2(now.wMinute) + Pad2(now.wSecond) + L"Z";
  std::wstringstream ss;
  ss << L"BEGIN:VCALENDAR\r\n"
     << L"VERSION:2.0\r\n"
     << L"PRODID:-//Cliente CalDAV Nativo//ES\r\n"
     << L"CALSCALE:GREGORIAN\r\n"
     << L"BEGIN:VTODO\r\n"
     << L"UID:" << task.uid << L"\r\n"
     << L"DTSTAMP:" << stamp << L"\r\n"
     << L"SUMMARY:" << EscapeText(task.title) << L"\r\n";
  if (!task.description.empty())
    ss << L"DESCRIPTION:" << EscapeText(task.description) << L"\r\n";
  if (!task.dueIso.empty()) {
    std::wstring due = ToIcalUtc(task.dueIso, task.dueAllDay);
    if (task.dueAllDay)
      ss << L"DUE;VALUE=DATE:" << due << L"\r\n";
    else
      ss << L"DUE:" << due << L"\r\n";
  }
  std::wstring status = task.status.empty() ? L"NEEDS-ACTION" : task.status;
  if (task.IsCompleted()) status = L"COMPLETED";
  ss << L"STATUS:" << status << L"\r\n";
  int pct = task.IsCompleted() ? 100 : task.percentComplete;
  if (pct < 0) pct = 0;
  if (pct > 100) pct = 100;
  ss << L"PERCENT-COMPLETE:" << pct << L"\r\n";
  if (task.priority > 0)
    ss << L"PRIORITY:" << task.priority << L"\r\n";
  if (task.IsCompleted())
    ss << L"COMPLETED:" << stamp << L"\r\n";
  ss << L"END:VTODO\r\n"
     << L"END:VCALENDAR\r\n";
  return ss.str();
}

/** params are uppercased by the line parser (e.g. TZID=EUROPE/MADRID). */
static std::string ExtractIcalParam(const std::string& paramsUpper, const char* keyUpper) {
  if (paramsUpper.empty() || !keyUpper) return {};
  const std::string key = std::string(keyUpper) + "=";
  size_t pos = 0;
  while (pos < paramsUpper.size()) {
    size_t found = paramsUpper.find(key, pos);
    if (found == std::string::npos) return {};
    if (found > 0 && paramsUpper[found - 1] != ';') {
      pos = found + 1;
      continue;
    }
    size_t valStart = found + key.size();
    size_t valEnd = paramsUpper.find(';', valStart);
    if (valEnd == std::string::npos) valEnd = paramsUpper.size();
    std::string v = paramsUpper.substr(valStart, valEnd - valStart);
    if (v.size() >= 2 && v.front() == '"' && v.back() == '"')
      v = v.substr(1, v.size() - 2);
    return v;
  }
  return {};
}

/** Collapse vendor paths like /FREEASSOCIATION…/EUROPE/MADRID → EUROPE/MADRID. */
static std::string NormalizeTzid(std::string tzid) {
  while (!tzid.empty() && (tzid.front() == '/' || tzid.front() == ' ')) tzid.erase(tzid.begin());
  while (!tzid.empty() && tzid.back() == ' ') tzid.pop_back();
  const size_t first = tzid.find('/');
  const size_t last = tzid.rfind('/');
  if (first != std::string::npos && last != std::string::npos && first != last) {
    const size_t prev = tzid.rfind('/', last - 1);
    if (prev != std::string::npos) tzid = tzid.substr(prev + 1);
  }
  if (tzid.rfind("MOZILLA/", 0) == 0) tzid = tzid.substr(8);
  return tzid;
}

static bool IsUtcTzid(const std::string& tzidUpper) {
  return tzidUpper == "UTC" || tzidUpper == "ETC/UTC" || tzidUpper == "ETC/GMT" ||
         tzidUpper == "GMT" || tzidUpper == "ZULU" || tzidUpper == "ETC/ZULU" ||
         tzidUpper == "ETC/GMT+0" || tzidUpper == "ETC/GMT-0";
}

/** Map common IANA names (uppercased) to Windows TimeZoneKeyName. */
static const wchar_t* IanaToWindowsTzKey(const std::string& ianaUpper) {
  struct MapEntry {
    const char* iana;
    const wchar_t* win;
  };
  static const MapEntry kMap[] = {
      {"EUROPE/MADRID", L"Romance Standard Time"},
      {"EUROPE/PARIS", L"Romance Standard Time"},
      {"EUROPE/BRUSSELS", L"Romance Standard Time"},
      {"EUROPE/COPENHAGEN", L"Romance Standard Time"},
      {"ATLANTIC/CANARY", L"Greenwich Standard Time"},
      {"ATLANTIC/MADEIRA", L"Greenwich Standard Time"},
      {"ATLANTIC/FAROE", L"Greenwich Standard Time"},
      {"EUROPE/LISBON", L"GMT Standard Time"},
      {"EUROPE/LONDON", L"GMT Standard Time"},
      {"EUROPE/DUBLIN", L"GMT Standard Time"},
      {"EUROPE/BERLIN", L"W. Europe Standard Time"},
      {"EUROPE/ROME", L"W. Europe Standard Time"},
      {"EUROPE/AMSTERDAM", L"W. Europe Standard Time"},
      {"EUROPE/VIENNA", L"W. Europe Standard Time"},
      {"EUROPE/STOCKHOLM", L"W. Europe Standard Time"},
      {"EUROPE/ZURICH", L"W. Europe Standard Time"},
      {"EUROPE/OSLO", L"W. Europe Standard Time"},
      {"EUROPE/LUXEMBOURG", L"W. Europe Standard Time"},
      {"EUROPE/PRAGUE", L"Central Europe Standard Time"},
      {"EUROPE/BUDAPEST", L"Central Europe Standard Time"},
      {"EUROPE/BELGRADE", L"Central Europe Standard Time"},
      {"EUROPE/WARSAW", L"Central European Standard Time"},
      {"EUROPE/ATHENS", L"GTB Standard Time"},
      {"EUROPE/BUCHAREST", L"GTB Standard Time"},
      {"EUROPE/HELSINKI", L"FLE Standard Time"},
      {"EUROPE/KIEV", L"FLE Standard Time"},
      {"EUROPE/KYIV", L"FLE Standard Time"},
      {"EUROPE/MOSCOW", L"Russian Standard Time"},
      {"EUROPE/ISTANBUL", L"Turkey Standard Time"},
      {"AFRICA/CASABLANCA", L"Morocco Standard Time"},
      {"AMERICA/NEW_YORK", L"Eastern Standard Time"},
      {"AMERICA/TORONTO", L"Eastern Standard Time"},
      {"AMERICA/CHICAGO", L"Central Standard Time"},
      {"AMERICA/DENVER", L"Mountain Standard Time"},
      {"AMERICA/LOS_ANGELES", L"Pacific Standard Time"},
      {"AMERICA/MEXICO_CITY", L"Central Standard Time (Mexico)"},
      {"AMERICA/SAO_PAULO", L"E. South America Standard Time"},
      {"AMERICA/ARGENTINA/BUENOS_AIRES", L"Argentina Standard Time"},
      {"AMERICA/BUENOS_AIRES", L"Argentina Standard Time"},
      {"ASIA/TOKYO", L"Tokyo Standard Time"},
      {"ASIA/SHANGHAI", L"China Standard Time"},
      {"ASIA/HONG_KONG", L"China Standard Time"},
      {"ASIA/SINGAPORE", L"Singapore Standard Time"},
      {"ASIA/DUBAI", L"Arabian Standard Time"},
      {"ASIA/KOLKATA", L"India Standard Time"},
      {"ASIA/CALCUTTA", L"India Standard Time"},
      {"AUSTRALIA/SYDNEY", L"AUS Eastern Standard Time"},
      {"AUSTRALIA/MELBOURNE", L"AUS Eastern Standard Time"},
      {"PACIFIC/AUCKLAND", L"New Zealand Standard Time"},
  };
  for (const auto& e : kMap) {
    if (ianaUpper == e.iana) return e.win;
  }
  return nullptr;
}

static bool FindDynamicTimeZone(const wchar_t* winKey, DYNAMIC_TIME_ZONE_INFORMATION& out) {
  if (!winKey || !winKey[0]) return false;
  DYNAMIC_TIME_ZONE_INFORMATION dtzi{};
  for (DWORD i = 0;; ++i) {
    const DWORD rc = EnumDynamicTimeZoneInformation(i, &dtzi);
    if (rc == ERROR_NO_MORE_ITEMS) break;
    if (rc != ERROR_SUCCESS) continue;
    if (_wcsicmp(dtzi.TimeZoneKeyName, winKey) == 0) {
      out = dtzi;
      return true;
    }
  }
  return false;
}

static bool WindowsTzLocalToUtc(const SYSTEMTIME& localInTz, const wchar_t* winKey,
                                SYSTEMTIME& utcOut) {
  DYNAMIC_TIME_ZONE_INFORMATION dtzi{};
  if (!FindDynamicTimeZone(winKey, dtzi)) return false;
  TIME_ZONE_INFORMATION tzi{};
  if (!GetTimeZoneInformationForYear(localInTz.wYear, &dtzi, &tzi)) {
    ZeroMemory(&tzi, sizeof(tzi));
    tzi.Bias = dtzi.Bias;
    tzi.StandardBias = dtzi.StandardBias;
    tzi.DaylightBias = dtzi.DaylightBias;
    tzi.StandardDate = dtzi.StandardDate;
    tzi.DaylightDate = dtzi.DaylightDate;
  }
  return TzSpecificLocalTimeToSystemTime(&tzi, &localInTz, &utcOut) != FALSE;
}

static bool ResolveTzidToUtc(const SYSTEMTIME& wall, const std::string& tzidRawUpper,
                             SYSTEMTIME& utcOut) {
  const std::string tzid = NormalizeTzid(tzidRawUpper);
  if (tzid.empty()) return false;
  if (IsUtcTzid(tzid)) {
    utcOut = wall;
    return true;
  }
  if (const wchar_t* win = IanaToWindowsTzKey(tzid)) {
    if (WindowsTzLocalToUtc(wall, win, utcOut)) return true;
  }
  // Outlook sometimes embeds the Windows key directly (already uppercased in params).
  std::wstring winKey = Utf8ToWide(tzid);
  // Title-ish restore not needed: FindDynamicTimeZone is case-insensitive.
  if (WindowsTzLocalToUtc(wall, winKey.c_str(), utcOut)) return true;
  return false;
}

static std::wstring FormatUtcIso(const SYSTEMTIME& utc) {
  wchar_t buf[40];
  swprintf(buf, 40, L"%04d-%02d-%02dT%02d:%02d:%02dZ", utc.wYear, utc.wMonth, utc.wDay, utc.wHour,
           utc.wMinute, utc.wSecond);
  return buf;
}

static std::wstring ParseIcalDate(const std::string& rawIn, const std::string& params) {
  std::string raw = rawIn;
  // Trim
  while (!raw.empty() && isspace(static_cast<unsigned char>(raw.front()))) raw.erase(raw.begin());
  while (!raw.empty() && isspace(static_cast<unsigned char>(raw.back()))) raw.pop_back();
  bool isDate = params.find("VALUE=DATE") != std::string::npos ||
                (raw.size() == 8 && raw.find('T') == std::string::npos);
  try {
    if (isDate && raw.size() >= 8) {
      int y = std::stoi(raw.substr(0, 4));
      int m = std::stoi(raw.substr(4, 2));
      int d = std::stoi(raw.substr(6, 2));
      wchar_t buf[40];
      swprintf(buf, 40, L"%04d-%02d-%02dT00:00:00Z", y, m, d);
      return buf;
    }
    // YYYYMMDDTHHMMSS[Z]
    if (raw.size() >= 15 && raw[8] == 'T') {
      int y = std::stoi(raw.substr(0, 4));
      int m = std::stoi(raw.substr(4, 2));
      int d = std::stoi(raw.substr(6, 2));
      int hh = std::stoi(raw.substr(9, 2));
      int mi = std::stoi(raw.substr(11, 2));
      int se = std::stoi(raw.substr(13, 2));
      SYSTEMTIME wall{};
      wall.wYear = (WORD)y;
      wall.wMonth = (WORD)m;
      wall.wDay = (WORD)d;
      wall.wHour = (WORD)hh;
      wall.wMinute = (WORD)mi;
      wall.wSecond = (WORD)se;

      const bool isZ = raw.back() == 'Z' || (raw.size() > 15 && raw[15] == 'Z');
      if (isZ) return FormatUtcIso(wall);

      // TZID=… → convert that zone's wall time to UTC (UI then shows local).
      const std::string tzid = ExtractIcalParam(params, "TZID");
      if (!tzid.empty()) {
        SYSTEMTIME utc{};
        if (ResolveTzidToUtc(wall, tzid, utc)) return FormatUtcIso(utc);
      }

      // Floating time (no TZID): interpret as the PC's local zone.
      FILETIME ftLocal{}, ftUtc{};
      SystemTimeToFileTime(&wall, &ftLocal);
      LocalFileTimeToFileTime(&ftLocal, &ftUtc);
      SYSTEMTIME utc{};
      FileTimeToSystemTime(&ftUtc, &utc);
      return FormatUtcIso(utc);
    }
  } catch (...) {
    return Utf8ToWide(rawIn);
  }
  return Utf8ToWide(raw);
}

std::vector<CalendarEvent> ParseIcalEvents(const std::string& icsUtf8) {
  std::string text = icsUtf8;
  // Unfold
  std::string unfolded;
  unfolded.reserve(text.size());
  for (size_t i = 0; i < text.size(); ++i) {
    if ((text[i] == '\r' || text[i] == '\n') && i + 1 < text.size()) {
      size_t j = i;
      if (text[j] == '\r' && j + 1 < text.size() && text[j + 1] == '\n') j += 2;
      else if (text[j] == '\n' || text[j] == '\r') j += 1;
      if (j < text.size() && (text[j] == ' ' || text[j] == '\t')) {
        i = j;
        continue;
      }
    }
    unfolded.push_back(text[i] == '\r' ? '\n' : text[i]);
  }

  auto parseLine = [](const std::string& line, std::string& name, std::string& params,
                      std::string& value) {
    name.clear();
    params.clear();
    value.clear();
    size_t colon = line.find(':');
    if (colon == std::string::npos) return false;
    std::string left = line.substr(0, colon);
    value = line.substr(colon + 1);
    size_t semi = left.find(';');
    if (semi != std::string::npos) {
      name = left.substr(0, semi);
      params = left.substr(semi + 1);
      for (auto& c : params) c = (char)toupper((unsigned char)c);
    } else {
      name = left;
    }
    for (auto& c : name) c = (char)toupper((unsigned char)c);
    return true;
  };

  std::vector<CalendarEvent> events;
  size_t pos = 0;
  while (true) {
    size_t b = unfolded.find("BEGIN:VEVENT", pos);
    if (b == std::string::npos) break;
    size_t e = unfolded.find("END:VEVENT", b);
    if (e == std::string::npos) break;
    std::string block = unfolded.substr(b, e - b);
    CalendarEvent ev;
    bool allDay = false;
    std::string line;
    std::stringstream ss(block);
    bool inAlarm = false;
    EventAlarm curAlarm{};
    bool alarmHasTrigger = false;

    while (std::getline(ss, line)) {
      if (line.empty()) continue;
      std::string name, params, value;
      if (!parseLine(line, name, params, value)) continue;

      if (name == "BEGIN" && value == "VALARM") {
        inAlarm = true;
        curAlarm = EventAlarm{};
        alarmHasTrigger = false;
        continue;
      }
      if (name == "END" && value == "VALARM") {
        if (inAlarm && alarmHasTrigger) ev.alarms.push_back(curAlarm);
        inAlarm = false;
        continue;
      }
      if (name == "BEGIN" || name == "END") continue;

      if (inAlarm) {
        if (name == "TRIGGER") {
          int mins = 15;
          if (TriggerToMinutes(value, mins)) {
            curAlarm.minutesBefore = mins;
            alarmHasTrigger = true;
          }
        } else if (name == "DESCRIPTION") {
          curAlarm.description = UnescapeText(Utf8ToWide(value));
        }
        continue;
      }

      if (name == "UID")
        ev.uid = Utf8ToWide(value);
      else if (name == "SUMMARY")
        ev.title = UnescapeText(Utf8ToWide(value));
      else if (name == "DESCRIPTION")
        ev.description = NormalizeCalendarDescription(UnescapeText(Utf8ToWide(value)));
      else if (name == "LOCATION")
        ev.location = UnescapeText(Utf8ToWide(value));
      else if (name == "DTSTART") {
        if (params.find("VALUE=DATE") != std::string::npos || value.size() == 8) allDay = true;
        ev.startIso = ParseIcalDate(value, params);
      } else if (name == "DTEND") {
        ev.endIso = ParseIcalDate(value, params);
      }
    }
    if (ev.title.empty()) ev.title = L"(Sin título)";
    if (ev.uid.empty()) ev.uid = NewUid();
    if (ev.endIso.empty()) ev.endIso = ev.startIso;
    ev.allDay = allDay;
    if (!ev.startIso.empty()) events.push_back(std::move(ev));
    pos = e + 10;
  }
  return events;
}

std::vector<CalendarTask> ParseIcalTodos(const std::string& icsUtf8) {
  std::string text = icsUtf8;
  std::string unfolded;
  unfolded.reserve(text.size());
  for (size_t i = 0; i < text.size(); ++i) {
    if ((text[i] == '\r' || text[i] == '\n') && i + 1 < text.size()) {
      size_t j = i;
      if (text[j] == '\r' && j + 1 < text.size() && text[j + 1] == '\n') j += 2;
      else if (text[j] == '\n' || text[j] == '\r') j += 1;
      if (j < text.size() && (text[j] == ' ' || text[j] == '\t')) {
        i = j;
        continue;
      }
    }
    unfolded.push_back(text[i] == '\r' ? '\n' : text[i]);
  }

  auto parseLine = [](const std::string& line, std::string& name, std::string& params,
                      std::string& value) {
    name.clear();
    params.clear();
    value.clear();
    size_t colon = line.find(':');
    if (colon == std::string::npos) return false;
    std::string left = line.substr(0, colon);
    value = line.substr(colon + 1);
    size_t semi = left.find(';');
    if (semi != std::string::npos) {
      name = left.substr(0, semi);
      params = left.substr(semi + 1);
      for (auto& c : params) c = (char)toupper((unsigned char)c);
    } else {
      name = left;
    }
    for (auto& c : name) c = (char)toupper((unsigned char)c);
    return true;
  };

  std::vector<CalendarTask> tasks;
  size_t pos = 0;
  while (true) {
    size_t b = unfolded.find("BEGIN:VTODO", pos);
    if (b == std::string::npos) break;
    size_t e = unfolded.find("END:VTODO", b);
    if (e == std::string::npos) break;
    std::string block = unfolded.substr(b, e - b);
    CalendarTask task;
    task.status = L"NEEDS-ACTION";
    std::string line;
    std::stringstream ss(block);
    while (std::getline(ss, line)) {
      if (line.empty()) continue;
      std::string name, params, value;
      if (!parseLine(line, name, params, value)) continue;
      if (name == "BEGIN" || name == "END") continue;
      if (name == "UID")
        task.uid = Utf8ToWide(value);
      else if (name == "SUMMARY")
        task.title = UnescapeText(Utf8ToWide(value));
      else if (name == "DESCRIPTION")
        task.description = NormalizeCalendarDescription(UnescapeText(Utf8ToWide(value)));
      else if (name == "DUE") {
        task.dueAllDay =
            params.find("VALUE=DATE") != std::string::npos || value.size() == 8;
        task.dueIso = ParseIcalDate(value, params);
      } else if (name == "STATUS") {
        task.status = Utf8ToWide(value);
        for (auto& c : task.status) c = (wchar_t)towupper(c);
      } else if (name == "PERCENT-COMPLETE") {
        try {
          task.percentComplete = std::stoi(value);
        } catch (...) {
        }
      } else if (name == "PRIORITY") {
        try {
          task.priority = std::stoi(value);
        } catch (...) {
        }
      } else if (name == "COMPLETED") {
        task.status = L"COMPLETED";
        if (task.percentComplete < 100) task.percentComplete = 100;
      }
    }
    if (task.title.empty()) task.title = L"(Sin título)";
    if (task.uid.empty()) task.uid = NewUid();
    if (task.IsCompleted()) {
      task.status = L"COMPLETED";
      task.percentComplete = 100;
    }
    tasks.push_back(std::move(task));
    pos = e + 9;
  }
  return tasks;
}

bool IsoToLocalSystemTime(const std::wstring& iso, SYSTEMTIME& stLocal, bool& hasTime) {
  SYSTEMTIME st{};
  if (!ParseIso(iso, st, hasTime)) return false;
  if (hasTime && iso.find(L'Z') != std::wstring::npos) {
    FILETIME ftUtc{}, ftLocal{};
    if (!SystemTimeToFileTime(&st, &ftUtc)) return false;
    if (!FileTimeToLocalFileTime(&ftUtc, &ftLocal)) return false;
    if (!FileTimeToSystemTime(&ftLocal, &stLocal)) return false;
  } else {
    stLocal = st;
  }
  return true;
}

std::wstring LocalSystemTimeToIso(const SYSTEMTIME& st, bool allDay) {
  wchar_t buf[40];
  if (allDay) {
    swprintf(buf, 40, L"%04d-%02d-%02d", st.wYear, st.wMonth, st.wDay);
  } else {
    swprintf(buf, 40, L"%04d-%02d-%02dT%02d:%02d", st.wYear, st.wMonth, st.wDay, st.wHour,
             st.wMinute);
  }
  return buf;
}

std::wstring FormatDisplayDate(const std::wstring& iso, bool allDay) {
  SYSTEMTIME st{};
  bool hasTime = false;
  // Always show local wall time (ISO from CalDAV is often …Z / UTC).
  if (!IsoToLocalSystemTime(iso, st, hasTime)) return iso;
  wchar_t buf[64];
  if (allDay || !hasTime) {
    swprintf(buf, 64, L"%02d/%02d/%04d", st.wDay, st.wMonth, st.wYear);
  } else {
    swprintf(buf, 64, L"%02d/%02d/%04d %02d:%02d", st.wDay, st.wMonth, st.wYear, st.wHour,
             st.wMinute);
  }
  return buf;
}

static int LocalDayNumber(const SYSTEMTIME& st) {
  SYSTEMTIME noon = st;
  noon.wHour = 12;
  noon.wMinute = noon.wSecond = noon.wMilliseconds = 0;
  SYSTEMTIME utc{};
  FILETIME ft{};
  if (!TzSpecificLocalTimeToSystemTime(nullptr, &noon, &utc) || !SystemTimeToFileTime(&utc, &ft)) {
    return (int)st.wYear * 10000 + (int)st.wMonth * 100 + (int)st.wDay;
  }
  ULARGE_INTEGER u{};
  u.LowPart = ft.dwLowDateTime;
  u.HighPart = ft.dwHighDateTime;
  return (int)(u.QuadPart / (86400ULL * 10000000ULL));
}

static const wchar_t* WeekdayShortEs(WORD dow) {
  static const wchar_t* names[] = {L"dom", L"lun", L"mar", L"mié", L"jue", L"vie", L"sáb"};
  if (dow > 6) return L"";
  return names[dow];
}

std::wstring FormatFriendlyDate(const std::wstring& iso, bool allDay) {
  SYSTEMTIME st{};
  bool hasTime = false;
  if (!IsoToLocalSystemTime(iso, st, hasTime)) return iso;
  SYSTEMTIME today{};
  GetLocalTime(&today);
  const int diff = LocalDayNumber(st) - LocalDayNumber(today);

  // Ensure wDayOfWeek is filled (ISO parse may leave it at 0).
  {
    SYSTEMTIME noon = st;
    noon.wHour = 12;
    noon.wMinute = noon.wSecond = noon.wMilliseconds = 0;
    SYSTEMTIME utc{}, local{};
    if (TzSpecificLocalTimeToSystemTime(nullptr, &noon, &utc) &&
        SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local)) {
      st.wDayOfWeek = local.wDayOfWeek;
    }
  }

  wchar_t timePart[16] = L"";
  if (!allDay && hasTime) {
    swprintf(timePart, 16, L" %02d:%02d", st.wHour, st.wMinute);
  }

  wchar_t buf[80];
  if (diff == 0) {
    swprintf(buf, 80, L"Hoy%s", timePart);
    return buf;
  }
  if (diff == 1) {
    swprintf(buf, 80, L"Mañana%s", timePart);
    return buf;
  }
  if (diff == -1) {
    swprintf(buf, 80, L"Ayer%s", timePart);
    return buf;
  }
  if (diff > 1 && diff < 7) {
    swprintf(buf, 80, L"%s %02d/%02d%s", WeekdayShortEs(st.wDayOfWeek), st.wDay, st.wMonth,
             timePart);
    return buf;
  }
  return FormatDisplayDate(iso, allDay);
}

bool IsTaskOverdue(const CalendarTask& task) {
  if (task.IsCompleted() || task.dueIso.empty()) return false;
  SYSTEMTIME due{}, today{};
  bool hasTime = false;
  if (!IsoToLocalSystemTime(task.dueIso, due, hasTime)) return false;
  GetLocalTime(&today);
  due.wHour = due.wMinute = due.wSecond = due.wMilliseconds = 0;
  today.wHour = today.wMinute = today.wSecond = today.wMilliseconds = 0;
  return LocalDayNumber(due) < LocalDayNumber(today);
}

static bool LocalSystemTimeToUtcUll(const SYSTEMTIME& local, ULONGLONG& out) {
  SYSTEMTIME utc{};
  FILETIME ft{};
  if (!TzSpecificLocalTimeToSystemTime(nullptr, &local, &utc)) return false;
  if (!SystemTimeToFileTime(&utc, &ft)) return false;
  ULARGE_INTEGER u{};
  u.LowPart = ft.dwLowDateTime;
  u.HighPart = ft.dwHighDateTime;
  out = u.QuadPart;
  return true;
}

bool IsEventBeforeToday(const CalendarEvent& ev) {
  SYSTEMTIME now{};
  GetLocalTime(&now);
  SYSTEMTIME todayStart = now;
  todayStart.wHour = 0;
  todayStart.wMinute = 0;
  todayStart.wSecond = 0;
  todayStart.wMilliseconds = 0;

  ULONGLONG todayU = 0;
  if (!LocalSystemTimeToUtcUll(todayStart, todayU)) return false;

  const std::wstring& ref = !ev.endIso.empty() ? ev.endIso : ev.startIso;
  SYSTEMTIME endLocal{};
  bool hasTime = false;
  if (!IsoToLocalSystemTime(ref, endLocal, hasTime)) return false;

  // All-day VALUE=DATE DTEND is exclusive (midnight of the day after the last day).
  if (ev.allDay) {
    endLocal.wHour = 0;
    endLocal.wMinute = 0;
    endLocal.wSecond = 0;
    endLocal.wMilliseconds = 0;
  }

  ULONGLONG endU = 0;
  if (!LocalSystemTimeToUtcUll(endLocal, endU)) return false;

  if (ev.allDay) {
    return endU <= todayU;
  }
  return endU < todayU;
}
