#pragma once

#include "types.h"
#include <string>
#include <vector>

std::wstring ToIcalUtc(const std::wstring& iso, bool allDay = false);
std::wstring BuildIcal(const CalendarEvent& ev);
std::vector<CalendarEvent> ParseIcalEvents(const std::string& icsUtf8);
std::wstring Utf8ToWide(const std::string& s);
std::string WideToUtf8(const std::wstring& s);
std::wstring NewUid();
std::wstring FormatDisplayDate(const std::wstring& iso, bool allDay);
