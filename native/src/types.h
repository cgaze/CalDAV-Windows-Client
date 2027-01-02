#pragma once

#include <string>
#include <vector>
#include <optional>

struct EventAlarm {
  // Minutes before DTSTART (positive = before). Stored/synced as TRIGGER:-PTxxM / -PTnH / -PnD.
  int minutesBefore = 15;
  std::wstring description;  // optional DISPLAY description
};

struct CalendarEvent {
  std::wstring uid;
  std::wstring title;
  std::wstring description;
  std::wstring location;
  std::wstring startIso;  // ISO-8601 UTC
  std::wstring endIso;
  bool allDay = false;
  std::wstring href;
  std::wstring etag;
  std::vector<EventAlarm> alarms;
  std::wstring calendarId;
  std::wstring calendarName;
};

/** CalDAV VTODO task. */
struct CalendarTask {
  std::wstring uid;
  std::wstring title;
  std::wstring description;
  std::wstring dueIso;       // optional due date/time (ISO local or …Z)
  bool dueAllDay = false;
  std::wstring status;       // NEEDS-ACTION | COMPLETED | IN-PROCESS | CANCELLED
  int percentComplete = 0;   // 0–100
  int priority = 0;          // 0=undefined, 1=highest … 9=lowest
  std::wstring href;
  std::wstring etag;
  std::wstring calendarId;
  std::wstring calendarName;

  bool IsCompleted() const {
    return status == L"COMPLETED" || percentComplete >= 100;
  }
};

struct CalendarAccount {
  std::wstring id;
  std::wstring displayName;
  std::wstring serverUrl;
  std::wstring username;
  std::wstring password;
  std::wstring calendarUrl;
  bool enabled = true;
  bool rememberPassword = true;
};

struct DiscoveredCalendar {
  std::wstring url;
  std::wstring displayName;
};

struct DiscoverResult {
  bool ok = false;
  std::wstring error;
  std::wstring warning;
  std::vector<DiscoveredCalendar> calendars;
};

struct ConnectionConfig {
  std::wstring serverUrl;
  std::wstring username;
  std::wstring password;
  std::wstring calendarUrl;
  bool demoMode = false;
  bool rememberPassword = true;
  // If true, closing the main window hides to the notification area instead of exiting.
  bool closeToTray = false;
  // If true, fire Windows tray balloons for due VALARM reminders.
  bool systemNotifications = true;
  // Auto-sync interval in minutes; 0 = disabled. Default 5.
  int autoRefreshMinutes = 5;
};

struct ConnectResult {
  bool ok = false;
  std::wstring calendarUrl;
  std::wstring calendarDisplayName;
  std::wstring error;
};
