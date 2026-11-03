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
};

struct ConnectResult {
  bool ok = false;
  std::wstring calendarUrl;
  std::wstring calendarDisplayName;
  std::wstring error;
};
