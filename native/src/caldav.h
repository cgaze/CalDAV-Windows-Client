#pragma once

#include "types.h"
#include <string>
#include <vector>

class CalDavClient {
 public:
  ConnectResult Connect(const ConnectionConfig& cfg);
  std::vector<CalendarEvent> ListEvents(const ConnectionConfig& cfg,
                                        const std::wstring& startIso,
                                        const std::wstring& endIso);
  CalendarEvent PutEvent(const ConnectionConfig& cfg, const CalendarEvent& input);
  void UpdateEvent(const ConnectionConfig& cfg, const CalendarEvent& input);
  void RemoveEvent(const ConnectionConfig& cfg, const CalendarEvent& ev);

  std::wstring LastError() const { return lastError_; }

 private:
  std::wstring lastError_;
};
