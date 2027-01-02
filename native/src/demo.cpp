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
  a.calendarId = L"demo://personal/";
  a.calendarName = L"Personal";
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
  b.calendarId = L"demo://personal/";
  b.calendarName = L"Personal";
  b.alarms.push_back(EventAlarm{1440, L"Mañana vence el informe"});

  CalendarEvent c;
  c.uid = L"demo-3@cliente-caldav";
  c.title = L"Día libre";
  c.allDay = true;
  c.startIso = DaysFromNow(7, 0, 0);
  c.endIso = DaysFromNow(8, 0, 0);
  c.href = L"demo://demo-3.ics";
  c.calendarId = L"demo://personal/";
  c.calendarName = L"Personal";

  CalendarEvent d;
  d.uid = L"demo-4@cliente-caldav";
  d.title = L"Revisión con cliente";
  d.description = L"Evento del calendario de trabajo (modo demo).";
  d.location = L"Oficina";
  d.startIso = DaysFromNow(2, 16, 0);
  d.endIso = DaysFromNow(2, 17, 0);
  d.href = L"demo://demo-4.ics";
  d.calendarId = L"demo://trabajo/";
  d.calendarName = L"Trabajo";
  d.alarms.push_back(EventAlarm{30, L""});

  events_ = {a, b, c, d};

  CalendarTask t1;
  t1.uid = L"task-1@cliente-caldav";
  t1.title = L"Preparar presentación";
  t1.description = L"Diapositivas para la reunión de equipo.";
  t1.dueIso = DaysFromNow(1, 9, 0);
  t1.status = L"NEEDS-ACTION";
  t1.priority = 1;
  t1.href = L"demo://task-1.ics";
  t1.calendarId = L"demo://personal/";
  t1.calendarName = L"Personal";

  CalendarTask t2;
  t2.uid = L"task-2@cliente-caldav";
  t2.title = L"Revisar facturas";
  t2.dueIso = DaysFromNow(2, 0, 0);
  t2.dueAllDay = true;
  t2.status = L"IN-PROCESS";
  t2.percentComplete = 40;
  t2.priority = 5;
  t2.href = L"demo://task-2.ics";
  t2.calendarId = L"demo://trabajo/";
  t2.calendarName = L"Trabajo";

  CalendarTask t3;
  t3.uid = L"task-3@cliente-caldav";
  t3.title = L"Actualizar documentación";
  t3.status = L"COMPLETED";
  t3.percentComplete = 100;
  t3.href = L"demo://task-3.ics";
  t3.calendarId = L"demo://personal/";
  t3.calendarName = L"Personal";

  tasks_ = {t1, t2, t3};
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
  if (ev.calendarId.empty()) {
    ev.calendarId = L"demo://personal/";
    ev.calendarName = L"Personal";
  }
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

std::vector<CalendarTask> DemoStore::ListTasks() const {
  auto copy = tasks_;
  std::sort(copy.begin(), copy.end(), [](const CalendarTask& x, const CalendarTask& y) {
    if (x.IsCompleted() != y.IsCompleted()) return !x.IsCompleted();
    return x.dueIso < y.dueIso;
  });
  return copy;
}

CalendarTask DemoStore::CreateTask(const CalendarTask& input) {
  CalendarTask t = input;
  if (t.uid.empty()) t.uid = NewUid();
  t.href = L"demo://" + t.uid + L".ics";
  if (t.calendarId.empty()) {
    t.calendarId = L"demo://personal/";
    t.calendarName = L"Personal";
  }
  tasks_.push_back(t);
  return t;
}

void DemoStore::UpdateTask(const CalendarTask& input) {
  for (auto& t : tasks_) {
    if (t.uid == input.uid) {
      t = input;
      return;
    }
  }
}

void DemoStore::DeleteTask(const std::wstring& uid) {
  tasks_.erase(std::remove_if(tasks_.begin(), tasks_.end(),
                              [&](const CalendarTask& t) { return t.uid == uid; }),
               tasks_.end());
}
