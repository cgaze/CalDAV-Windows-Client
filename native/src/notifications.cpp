#include "notifications.h"
#include "ical.h"

#include <filesystem>
#include <fstream>
#include <windows.h>

namespace {

ULONGLONG FileTimeToUll(const FILETIME& ft) {
  ULARGE_INTEGER u{};
  u.LowPart = ft.dwLowDateTime;
  u.HighPart = ft.dwHighDateTime;
  return u.QuadPart;
}

bool LocalSystemTimeToUtcFileTime(const SYSTEMTIME& local, FILETIME& utcOut) {
  SYSTEMTIME utc{};
  if (!TzSpecificLocalTimeToSystemTime(nullptr, &local, &utc)) return false;
  return SystemTimeToFileTime(&utc, &utcOut) != FALSE;
}

constexpr ULONGLONG k100nsPerSec = 10000000ULL;
// Keep due until 10 minutes after event start so a missed timer tick still notifies.
constexpr ULONGLONG kKeepAfterStartSec = 10 * 60;

}  // namespace

std::wstring AlarmNotifier::MakeKey(const CalendarEvent& ev, const EventAlarm& alarm) {
  return ev.uid + L"|" + std::to_wstring(alarm.minutesBefore) + L"|" + ev.startIso;
}

void AlarmNotifier::LoadFired(const std::wstring& path) {
  fired_.clear();
  std::ifstream in{std::filesystem::path(path)};
  if (!in) return;
  std::string line;
  while (std::getline(in, line)) {
    if (line.empty()) continue;
    fired_.insert(Utf8ToWide(line));
  }
}

void AlarmNotifier::SaveFired(const std::wstring& path) const {
  std::ofstream out{std::filesystem::path(path), std::ios::trunc};
  if (!out) return;
  size_t n = 0;
  for (const auto& k : fired_) {
    if (n++ >= 400) break;
    out << WideToUtf8(k) << '\n';
  }
}

void AlarmNotifier::MarkFired(const std::wstring& key) {
  fired_.insert(key);
}

std::vector<AlarmNotifier::DueAlarm> AlarmNotifier::CollectDue(
    const std::vector<CalendarEvent>& events) {
  std::vector<DueAlarm> due;
  FILETIME nowFt{};
  GetSystemTimeAsFileTime(&nowFt);
  const ULONGLONG now = FileTimeToUll(nowFt);

  for (const auto& ev : events) {
    if (ev.alarms.empty() || ev.startIso.empty()) continue;

    SYSTEMTIME startLocal{};
    bool hasTime = false;
    if (!IsoToLocalSystemTime(ev.startIso, startLocal, hasTime)) continue;
    if (ev.allDay) {
      startLocal.wHour = 9;
      startLocal.wMinute = 0;
      startLocal.wSecond = 0;
      startLocal.wMilliseconds = 0;
    }

    FILETIME startUtcFt{};
    if (!LocalSystemTimeToUtcFileTime(startLocal, startUtcFt)) continue;
    const ULONGLONG startUtc = FileTimeToUll(startUtcFt);

    for (const auto& alarm : ev.alarms) {
      const int mins = alarm.minutesBefore < 0 ? 0 : alarm.minutesBefore;
      const ULONGLONG fireUtc =
          startUtc - static_cast<ULONGLONG>(mins) * 60ULL * k100nsPerSec;
      if (now < fireUtc) continue;
      if (now > startUtc + kKeepAfterStartSec * k100nsPerSec) continue;

      const std::wstring key = MakeKey(ev, alarm);
      if (fired_.count(key)) continue;

      DueAlarm d;
      d.key = key;
      d.title = ev.title.empty() ? L"(Sin título)" : ev.title;
      d.body = FormatAlarmLabel(alarm);
      const std::wstring when = FormatDisplayDate(ev.startIso, ev.allDay);
      if (!when.empty()) d.body += L" · Inicio: " + when;
      if (!ev.location.empty()) d.body += L" · " + ev.location;
      due.push_back(std::move(d));
    }
  }
  return due;
}
