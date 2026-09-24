#include "demo.h"
#include "ical.h"

#include <algorithm>
#include <windows.h>

static std::wstring DaysFromNow(int days, int hour, int minute) {
  SYSTEMTIME st{};
  GetLocalTime(&st);
  FILETIME ft{};
  SystemTimeToFileTime(&st, &ft);
  ULARGE_INTEGER u{};
  u.LowPart = ft.dwLowDateTime;
  u.HighPart = ft.dwHighDateTime;
  const ULONGLONG day100ns = 86400ULL * 10000000ULL;
  u.QuadPart += (LONGLONG)days * day100ns;
  ft.dwLowDateTime = u.LowPart;
  ft.dwHighDateTime = u.HighPart;
  FileTimeToSystemTime(&ft, &st);
  st.wHour = (WORD)hour;
  st.wMinute = (WORD)minute;
  st.wSecond = 0;
  wchar_t buf[40];
  swprintf(buf, 40, L"%04d-%02d-%02dT%02d:%02d:00", st.wYear, st.wMonth, st.wDay, st.wHour,
           st.wMinute);
  return buf;
}

DemoStore::DemoStore() {
  CalendarEvent a;
  a.uid = L"demo-1@cliente-caldav";
  a.title = L"Reunión de equipo";
  a.description = L"Revisión semanal del proyecto (modo demo).";
  a.location = L"Sala A";
  a.startIso = DaysFromNow(1, 10, 0);
  a.endIso = DaysFromNow(1, 11, 0);
  a.href = L"demo://demo-1.ics";
  a.alarms.push_back(EventAlarm{15, L"Reunión en 15 minutos"});
  a.alarms.push_back(EventAlarm{60, L""});

  CalendarEvent b;
  b.uid = L"demo-2@cliente-caldav";
  b.title = L"Entrega de informe";
  b.description = L"Enviar el informe mensual.";
  b.location = L"";
  b.startIso = DaysFromNow(3, 9, 0);
  b.endIso = DaysFromNow(3, 9, 30);
  b.href = L"demo://demo-2.ics";
  b.alarms.push_back(EventAlarm{1440, L"Mañana vence el informe"});

  CalendarEvent c;
  c.uid = L"demo-3@cliente-caldav";
  c.title = L"Día libre";
  c.allDay = true;
  c.startIso = DaysFromNow(7, 0, 0);
  c.endIso = DaysFromNow(8, 0, 0);
  c.href = L"demo://demo-3.ics";

  events_ = {a, b, c};
}

std::vector<CalendarEvent> DemoStore::List() const {
  auto copy = events_;
  std::sort(copy.begin(), copy.end(),
            [](const CalendarEvent& x, const CalendarEvent& y) { return x.startIso < y.startIso; });
  return copy;
}

CalendarEvent DemoStore::Create(const CalendarEvent& input) {
  CalendarEvent ev = input;
  if (ev.uid.empty()) ev.uid = NewUid();
  ev.href = L"demo://" + ev.uid + L".ics";
  events_.push_back(ev);
  return ev;
}

void DemoStore::Update(const CalendarEvent& input) {
  for (auto& e : events_) {
    if (e.uid == input.uid) {
      e = input;
      return;
    }
  }
}

void DemoStore::Delete(const std::wstring& uid) {
  events_.erase(std::remove_if(events_.begin(), events_.end(),
                               [&](const CalendarEvent& e) { return e.uid == uid; }),
                events_.end());
}
