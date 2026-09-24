#pragma once

#include <string>
#include <vector>
#include <optional>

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
};

struct ConnectionConfig {
  std::wstring serverUrl;
  std::wstring username;
  std::wstring password;
  std::wstring calendarUrl;
  bool demoMode = false;
};

struct ConnectResult {
  bool ok = false;
  std::wstring calendarUrl;
  std::wstring calendarDisplayName;
  std::wstring error;
};
