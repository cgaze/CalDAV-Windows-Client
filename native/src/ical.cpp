#include "ical.h"

#include <cctype>
#include <random>
#include <sstream>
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
  ss << L"END:VEVENT\r\n"
     << L"END:VCALENDAR\r\n";
  return ss.str();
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
      wchar_t buf[40];
      bool isZ = raw.back() == 'Z' || (raw.size() > 15 && raw[15] == 'Z');
      if (isZ) {
        swprintf(buf, 40, L"%04d-%02d-%02dT%02d:%02d:%02dZ", y, m, d, hh, mi, se);
      } else {
        SYSTEMTIME local{};
        local.wYear = (WORD)y;
        local.wMonth = (WORD)m;
        local.wDay = (WORD)d;
        local.wHour = (WORD)hh;
        local.wMinute = (WORD)mi;
        local.wSecond = (WORD)se;
        FILETIME ftLocal{}, ftUtc{};
        SystemTimeToFileTime(&local, &ftLocal);
        LocalFileTimeToFileTime(&ftLocal, &ftUtc);
        SYSTEMTIME utc{};
        FileTimeToSystemTime(&ftUtc, &utc);
        swprintf(buf, 40, L"%04d-%02d-%02dT%02d:%02d:%02dZ", utc.wYear, utc.wMonth, utc.wDay,
                 utc.wHour, utc.wMinute, utc.wSecond);
      }
      return buf;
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
    while (std::getline(ss, line)) {
      if (line.empty() || line == "BEGIN:VEVENT") continue;
      size_t colon = line.find(':');
      if (colon == std::string::npos) continue;
      std::string left = line.substr(0, colon);
      std::string value = line.substr(colon + 1);
      std::string name = left;
      std::string params;
      size_t semi = left.find(';');
      if (semi != std::string::npos) {
        name = left.substr(0, semi);
        params = left.substr(semi + 1);
        for (auto& c : params) c = (char)toupper((unsigned char)c);
      }
      for (auto& c : name) c = (char)toupper((unsigned char)c);

      if (name == "UID") ev.uid = Utf8ToWide(value);
      else if (name == "SUMMARY") ev.title = UnescapeText(Utf8ToWide(value));
      else if (name == "DESCRIPTION") ev.description = UnescapeText(Utf8ToWide(value));
      else if (name == "LOCATION") ev.location = UnescapeText(Utf8ToWide(value));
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

std::wstring FormatDisplayDate(const std::wstring& iso, bool allDay) {
  SYSTEMTIME st{};
  bool hasTime = false;
  if (!ParseIso(iso, st, hasTime)) return iso;
  wchar_t buf[64];
  if (allDay || !hasTime) {
    swprintf(buf, 64, L"%02d/%02d/%04d", st.wDay, st.wMonth, st.wYear);
  } else {
    swprintf(buf, 64, L"%02d/%02d/%04d %02d:%02d", st.wDay, st.wMonth, st.wYear, st.wHour,
             st.wMinute);
  }
  return buf;
}
