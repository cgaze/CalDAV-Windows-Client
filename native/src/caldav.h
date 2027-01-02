#pragma once

#include "types.h"
#include <string>
#include <vector>

class CalDavClient {
 public:
  ConnectResult Connect(const ConnectionConfig& cfg);
  DiscoverResult DiscoverCalendars(const ConnectionConfig& cfg);
  std::vector<CalendarEvent> ListEvents(const ConnectionConfig& cfg,
                                        const std::wstring& startIso,
                                        const std::wstring& endIso);
  CalendarEvent PutEvent(const ConnectionConfig& cfg, const CalendarEvent& input);
  void UpdateEvent(const ConnectionConfig& cfg, const CalendarEvent& input);
  void RemoveEvent(const ConnectionConfig& cfg, const CalendarEvent& ev);

  std::vector<CalendarTask> ListTasks(const ConnectionConfig& cfg);
  CalendarTask PutTask(const ConnectionConfig& cfg, const CalendarTask& input);
  void UpdateTask(const ConnectionConfig& cfg, const CalendarTask& input);
  void RemoveTask(const ConnectionConfig& cfg, const CalendarTask& task);

  std::wstring LastError() const { return lastError_; }

 private:
  std::wstring lastError_;
};
