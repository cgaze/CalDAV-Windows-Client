#pragma once

#include "types.h"

#include <windows.h>
#include <string>
#include <vector>

std::wstring ToIcalUtc(const std::wstring& iso, bool allDay = false);
std::wstring BuildIcal(const CalendarEvent& ev);
std::wstring BuildIcalTodo(const CalendarTask& task);
std::vector<CalendarEvent> ParseIcalEvents(const std::string& icsUtf8);
std::vector<CalendarTask> ParseIcalTodos(const std::string& icsUtf8);
std::wstring Utf8ToWide(const std::string& s);
std::string WideToUtf8(const std::wstring& s);
std::wstring NewUid();
std::wstring FormatDisplayDate(const std::wstring& iso, bool allDay);
/** Compact relative label: «Hoy 14:00», «Mañana», «lun 03/11», etc. */
std::wstring FormatFriendlyDate(const std::wstring& iso, bool allDay);

/** Parse ISO (local or …Z) into a local SYSTEMTIME for UI controls. */
bool IsoToLocalSystemTime(const std::wstring& iso, SYSTEMTIME& stLocal, bool& hasTime);
/** Format a local SYSTEMTIME as YYYY-MM-DD or YYYY-MM-DDTHH:MM for event storage. */
std::wstring LocalSystemTimeToIso(const SYSTEMTIME& st, bool allDay);
/** True if the event ends before local midnight today (all-day DTEND treated as exclusive). */
bool IsEventBeforeToday(const CalendarEvent& ev);
/** True if an incomplete task has a due date before local midnight today. */
bool IsTaskOverdue(const CalendarTask& task);

/** Human-readable label, e.g. "15 min antes", "1 hora antes". */
std::wstring FormatAlarmLabel(const EventAlarm& alarm);
/** iCal TRIGGER value relative to start, e.g. -PT15M */
std::wstring AlarmToTrigger(const EventAlarm& alarm);
/** Parse TRIGGER (relative) into minutes before start; returns false if unsupported. */
bool TriggerToMinutes(const std::string& trigger, int& minutesBefore);
