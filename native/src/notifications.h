#pragma once

#include "types.h"

#include <string>
#include <unordered_set>
#include <vector>
#include <windows.h>

// Tracks which VALARM instances were already shown (persisted under AppData).
class AlarmNotifier {
 public:
  void LoadFired(const std::wstring& path);
  void SaveFired(const std::wstring& path) const;

  // Returns notifications that should fire now (due and not yet expired past start).
  struct DueAlarm {
    std::wstring title;
    std::wstring body;
    std::wstring key;
  };
  std::vector<DueAlarm> CollectDue(const std::vector<CalendarEvent>& events);

  void MarkFired(const std::wstring& key);

 private:
  std::unordered_set<std::wstring> fired_;
  static std::wstring MakeKey(const CalendarEvent& ev, const EventAlarm& alarm);
};

/** Visible on-screen toast (Win10/11 often suppress tray balloons). */
void ShowDesktopToast(HINSTANCE inst, HWND owner, const std::wstring& title,
                      const std::wstring& body);
