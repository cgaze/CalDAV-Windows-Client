#pragma once

#include "types.h"
#include <vector>

class DemoStore {
 public:
  DemoStore();
  std::vector<CalendarEvent> List() const;
  CalendarEvent Create(const CalendarEvent& input);
  void Update(const CalendarEvent& input);
  void Delete(const std::wstring& uid);

 private:
  std::vector<CalendarEvent> events_;
};
