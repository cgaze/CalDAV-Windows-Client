#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif

#include "resource.h"
#include "types.h"
#include "ical.h"
#include "caldav.h"
#include "demo.h"
#include "credentials.h"
#include "notifications.h"

#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <shlobj.h>
#include <shellapi.h>
#include <uxtheme.h>
#include <string>
#include <vector>
#include <memory>
#include <stdexcept>
#include <algorithm>
#include <cwctype>

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "uxtheme.lib")

namespace {

constexpr UINT WM_TRAYICON = WM_APP + 1;
constexpr UINT WM_TASK_CHECK = WM_APP + 2;
constexpr UINT_PTR IDT_ALARM_CHECK = 1;
constexpr UINT_PTR IDT_AUTO_REFRESH = 2;
constexpr UINT kAlarmCheckMs = 15000;
constexpr UINT kCheckStateUnchecked = INDEXTOSTATEIMAGEMASK(1);
constexpr UINT kCheckStateChecked = INDEXTOSTATEIMAGEMASK(2);

HINSTANCE g_inst = nullptr;
HWND g_main = nullptr;
HWND g_list = nullptr;
HWND g_monthcal = nullptr;
HWND g_status = nullptr;
HWND g_listHeader = nullptr;
HWND g_calLegend = nullptr;
HWND g_searchEdit = nullptr;
HWND g_emptyHint = nullptr;
HWND g_tooltips = nullptr;
HFONT g_uiFont = nullptr;
HFONT g_uiFontBold = nullptr;
HFONT g_contentFont = nullptr;      // Shared by calendar + list (coherent, slightly larger)
HFONT g_contentFontBold = nullptr;
HACCEL g_accel = nullptr;
std::wstring g_searchText;
std::wstring g_selectedUid;
std::wstring g_selectedCalendarId;

ConnectionConfig g_cfg;
std::vector<CalendarAccount> g_calendars;
int g_defaultCalendar = 0;
std::vector<CalendarAccount> g_liveCalendars;
int g_liveDefaultCalendar = 0;
std::unique_ptr<DemoStore> g_demo;
CalDavClient g_client;
std::vector<CalendarEvent> g_events;
std::vector<CalendarTask> g_tasks;
bool g_connected = false;
bool g_showPastEvents = false;
bool g_showCompletedTasks = false;
bool g_showTasks = false;  // false = events view, true = tasks view
SYSTEMTIME g_selectedDay{};  // calendar cursor; used to prefill «Nuevo evento»
constexpr int kMaxVisibleEvents = 100;
constexpr int kDefaultPastDays = 90;
constexpr int kDefaultFutureDays = 365;
SYSTEMTIME g_loadedStart{};
SYSTEMTIME g_loadedEnd{};
bool g_loadedRangeValid = false;
bool g_loadingEvents = false;
bool g_trayVisible = false;
bool g_trayPinnedForNotify = false;
bool g_exitRequested = false;
bool g_ignoreCheckNotify = false;
bool g_taskCheckBusy = false;
std::wstring g_pendingCheckUid;
std::wstring g_pendingCheckCalendarId;
bool g_pendingCheckCompleted = false;
int g_taskSortCol = 1;   // default: due date
bool g_taskSortAsc = true;
NOTIFYICONDATAW g_nid{};
AlarmNotifier g_alarms;

std::wstring AppDataDir() {
  wchar_t path[MAX_PATH]{};
  if (FAILED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, path))) {
    GetTempPathW(MAX_PATH, path);
  }
  std::wstring dir = std::wstring(path) + L"\\ClienteCalDAV";
  CreateDirectoryW(dir.c_str(), nullptr);
  return dir;
}

std::wstring SettingsPath() {
  return AppDataDir() + L"\\settings.ini";
}

std::wstring FiredAlarmsPath() {
  return AppDataDir() + L"\\fired_alarms.txt";
}

std::wstring MakeCalendarId(const std::wstring& calendarUrl) {
  return calendarUrl;
}

CalendarAccount* CalendarById(const std::wstring& id) {
  if (id.empty()) return nullptr;
  for (auto& c : g_calendars) {
    if (c.id == id) return &c;
  }
  return nullptr;
}

CalendarAccount* DefaultCalendarAccount() {
  if (g_calendars.empty()) return nullptr;
  if (g_defaultCalendar < 0 || g_defaultCalendar >= (int)g_calendars.size()) g_defaultCalendar = 0;
  return &g_calendars[g_defaultCalendar];
}

int EnabledCalendarCount() {
  int n = 0;
  for (const auto& c : g_calendars) {
    if (c.enabled) ++n;
  }
  return n;
}

bool ShowCalendarColors() {
  return EnabledCalendarCount() > 1 || (g_cfg.demoMode && g_calendars.size() > 1);
}

int CalendarColorIndex(const std::wstring& calendarId) {
  int idx = 0;
  for (const auto& cal : g_calendars) {
    if (!cal.enabled) continue;
    if (cal.id == calendarId) return idx;
    ++idx;
  }
  return 0;
}

COLORREF CalendarAccentColor(int index) {
  static const COLORREF kColors[] = {
      RGB(47, 111, 196), RGB(46, 139, 87),  RGB(196, 112, 32), RGB(122, 78, 184),
      RGB(196, 64, 96),  RGB(32, 140, 140), RGB(168, 132, 28), RGB(96, 96, 96),
  };
  return kColors[index % (int)(sizeof(kColors) / sizeof(kColors[0]))];
}

COLORREF CalendarRowColor(int index) {
  static const COLORREF kColors[] = {
      RGB(226, 238, 252), RGB(226, 244, 230), RGB(255, 238, 220), RGB(238, 230, 250),
      RGB(252, 228, 234), RGB(224, 244, 244), RGB(252, 246, 214), RGB(236, 236, 236),
  };
  return kColors[index % (int)(sizeof(kColors) / sizeof(kColors[0]))];
}

ConnectionConfig ConfigForAccount(const CalendarAccount& account) {
  ConnectionConfig cfg = g_cfg;
  cfg.serverUrl = account.serverUrl;
  cfg.username = account.username;
  cfg.password = account.password;
  cfg.calendarUrl = account.calendarUrl;
  cfg.rememberPassword = account.rememberPassword;
  cfg.demoMode = false;
  return cfg;
}

void SyncCfgFromDefaultCalendar() {
  CalendarAccount* cal = DefaultCalendarAccount();
  if (!cal) {
    if (!g_cfg.demoMode) {
      g_cfg.calendarUrl.clear();
    }
    return;
  }
  g_cfg.serverUrl = cal->serverUrl;
  g_cfg.username = cal->username;
  g_cfg.password = cal->password;
  g_cfg.calendarUrl = cal->calendarUrl;
  g_cfg.rememberPassword = cal->rememberPassword;
}

void EnsureDemoCalendars() {
  g_calendars.clear();
  CalendarAccount personal;
  personal.id = L"demo://personal/";
  personal.displayName = L"Personal";
  personal.serverUrl = L"demo://";
  personal.calendarUrl = personal.id;
  personal.enabled = true;
  CalendarAccount work;
  work.id = L"demo://trabajo/";
  work.displayName = L"Trabajo";
  work.serverUrl = L"demo://";
  work.calendarUrl = work.id;
  work.enabled = true;
  g_calendars.push_back(std::move(personal));
  g_calendars.push_back(std::move(work));
  g_defaultCalendar = 0;
  g_cfg.calendarUrl = L"demo://";
}

bool CalendarUrlAlreadyAdded(const std::wstring& url) {
  for (const auto& c : g_calendars) {
    if (c.calendarUrl == url) return true;
  }
  return false;
}

void PersistPassword() {
  const auto& persist = g_cfg.demoMode ? g_liveCalendars : g_calendars;
  for (const auto& cal : persist) {
    if (cal.username.empty()) continue;
    if (cal.rememberPassword && !cal.password.empty()) {
      SaveStoredPassword(cal.serverUrl, cal.username, cal.password);
    } else {
      bool stillUsed = false;
      for (const auto& other : persist) {
        if (other.rememberPassword && other.serverUrl == cal.serverUrl &&
            other.username == cal.username) {
          stillUsed = true;
          break;
        }
      }
      if (!stillUsed) DeleteStoredPassword(cal.serverUrl, cal.username);
    }
  }
}

void SaveSettings() {
  const std::wstring path = SettingsPath();
  SyncCfgFromDefaultCalendar();
  WritePrivateProfileStringW(L"conexion", L"url", g_cfg.serverUrl.c_str(), path.c_str());
  WritePrivateProfileStringW(L"conexion", L"usuario", g_cfg.username.c_str(), path.c_str());
  WritePrivateProfileStringW(L"conexion", L"calendario", g_cfg.calendarUrl.c_str(), path.c_str());
  WritePrivateProfileStringW(L"conexion", L"demo", g_cfg.demoMode ? L"1" : L"0", path.c_str());
  WritePrivateProfileStringW(L"conexion", L"recordar", g_cfg.rememberPassword ? L"1" : L"0",
                             path.c_str());
  const auto& persist = g_cfg.demoMode ? g_liveCalendars : g_calendars;
  const int persistDefault = g_cfg.demoMode ? g_liveDefaultCalendar : g_defaultCalendar;
  const int oldCount = (int)GetPrivateProfileIntW(L"conexion", L"calendarios", 0, path.c_str());
  WritePrivateProfileStringW(L"conexion", L"calendarios", std::to_wstring((int)persist.size()).c_str(),
                             path.c_str());
  WritePrivateProfileStringW(L"conexion", L"predeterminado", std::to_wstring(persistDefault).c_str(),
                             path.c_str());
  for (int i = 0; i < (int)persist.size(); ++i) {
    const auto& cal = persist[i];
    const std::wstring section = L"calendario" + std::to_wstring(i);
    WritePrivateProfileStringW(section.c_str(), L"id", cal.id.c_str(), path.c_str());
    WritePrivateProfileStringW(section.c_str(), L"nombre", cal.displayName.c_str(), path.c_str());
    WritePrivateProfileStringW(section.c_str(), L"url", cal.serverUrl.c_str(), path.c_str());
    WritePrivateProfileStringW(section.c_str(), L"usuario", cal.username.c_str(), path.c_str());
    WritePrivateProfileStringW(section.c_str(), L"calendario", cal.calendarUrl.c_str(), path.c_str());
    WritePrivateProfileStringW(section.c_str(), L"activo", cal.enabled ? L"1" : L"0", path.c_str());
    WritePrivateProfileStringW(section.c_str(), L"recordar", cal.rememberPassword ? L"1" : L"0",
                               path.c_str());
  }
  for (int i = (int)persist.size(); i < oldCount; ++i) {
    const std::wstring section = L"calendario" + std::to_wstring(i);
    WritePrivateProfileStringW(section.c_str(), nullptr, nullptr, path.c_str());
  }
  WritePrivateProfileStringW(L"ui", L"bandeja", g_cfg.closeToTray ? L"1" : L"0", path.c_str());
  WritePrivateProfileStringW(L"ui", L"notificaciones", g_cfg.systemNotifications ? L"1" : L"0",
                             path.c_str());
  WritePrivateProfileStringW(L"ui", L"refresco",
                             std::to_wstring(g_cfg.autoRefreshMinutes).c_str(), path.c_str());
  WritePrivateProfileStringW(L"ui", L"task_sort_col", std::to_wstring(g_taskSortCol).c_str(),
                             path.c_str());
  WritePrivateProfileStringW(L"ui", L"task_sort_asc", g_taskSortAsc ? L"1" : L"0", path.c_str());
  PersistPassword();
}

void LoadCalendarAccount(const std::wstring& path, int index, CalendarAccount& cal) {
  const std::wstring section = L"calendario" + std::to_wstring(index);
  wchar_t buf[1024]{};
  GetPrivateProfileStringW(section.c_str(), L"id", L"", buf, 1024, path.c_str());
  cal.id = buf;
  GetPrivateProfileStringW(section.c_str(), L"nombre", L"", buf, 1024, path.c_str());
  cal.displayName = buf;
  GetPrivateProfileStringW(section.c_str(), L"url", L"https://", buf, 1024, path.c_str());
  cal.serverUrl = buf;
  GetPrivateProfileStringW(section.c_str(), L"usuario", L"", buf, 1024, path.c_str());
  cal.username = buf;
  GetPrivateProfileStringW(section.c_str(), L"calendario", L"", buf, 1024, path.c_str());
  cal.calendarUrl = buf;
  GetPrivateProfileStringW(section.c_str(), L"activo", L"1", buf, 1024, path.c_str());
  cal.enabled = (buf[0] == L'1');
  GetPrivateProfileStringW(section.c_str(), L"recordar", L"1", buf, 1024, path.c_str());
  cal.rememberPassword = (buf[0] == L'1');
  if (cal.id.empty()) cal.id = MakeCalendarId(cal.calendarUrl);
  if (cal.displayName.empty()) cal.displayName = L"Calendario";
  cal.password.clear();
  if (cal.rememberPassword && !cal.username.empty()) {
    LoadStoredPassword(cal.serverUrl, cal.username, cal.password);
  }
}

void LoadSettings() {
  const std::wstring path = SettingsPath();
  wchar_t buf[1024]{};
  GetPrivateProfileStringW(L"conexion", L"url", L"https://", buf, 1024, path.c_str());
  g_cfg.serverUrl = buf;
  GetPrivateProfileStringW(L"conexion", L"usuario", L"", buf, 1024, path.c_str());
  g_cfg.username = buf;
  GetPrivateProfileStringW(L"conexion", L"calendario", L"", buf, 1024, path.c_str());
  g_cfg.calendarUrl = buf;
  GetPrivateProfileStringW(L"conexion", L"demo", L"1", buf, 1024, path.c_str());
  g_cfg.demoMode = (buf[0] == L'1');
  GetPrivateProfileStringW(L"conexion", L"recordar", L"1", buf, 1024, path.c_str());
  g_cfg.rememberPassword = (buf[0] == L'1');
  GetPrivateProfileStringW(L"ui", L"bandeja", L"0", buf, 1024, path.c_str());
  g_cfg.closeToTray = (buf[0] == L'1');
  GetPrivateProfileStringW(L"ui", L"notificaciones", L"1", buf, 1024, path.c_str());
  g_cfg.systemNotifications = (buf[0] == L'1');
  g_cfg.autoRefreshMinutes =
      (int)GetPrivateProfileIntW(L"ui", L"refresco", 5, path.c_str());
  if (g_cfg.autoRefreshMinutes < 0) g_cfg.autoRefreshMinutes = 0;
  if (g_cfg.autoRefreshMinutes > 120) g_cfg.autoRefreshMinutes = 120;
  g_taskSortCol = (int)GetPrivateProfileIntW(L"ui", L"task_sort_col", 1, path.c_str());
  if (g_taskSortCol < 0 || g_taskSortCol > 3) g_taskSortCol = 1;
  GetPrivateProfileStringW(L"ui", L"task_sort_asc", L"1", buf, 1024, path.c_str());
  g_taskSortAsc = (buf[0] == L'1');

  g_calendars.clear();
  g_liveCalendars.clear();
  g_defaultCalendar = (int)GetPrivateProfileIntW(L"conexion", L"predeterminado", 0, path.c_str());
  const int storedCount = (int)GetPrivateProfileIntW(L"conexion", L"calendarios", -1, path.c_str());
  if (storedCount > 0) {
    for (int i = 0; i < storedCount; ++i) {
      CalendarAccount cal;
      LoadCalendarAccount(path, i, cal);
      if (!cal.calendarUrl.empty()) g_calendars.push_back(std::move(cal));
    }
  } else if (!g_cfg.demoMode &&
             (!g_cfg.calendarUrl.empty() ||
              (!g_cfg.serverUrl.empty() && g_cfg.serverUrl != L"https://"))) {
    CalendarAccount cal;
    cal.serverUrl = g_cfg.serverUrl;
    cal.username = g_cfg.username;
    cal.calendarUrl = g_cfg.calendarUrl.empty() ? g_cfg.serverUrl : g_cfg.calendarUrl;
    cal.id = MakeCalendarId(cal.calendarUrl);
    cal.displayName = L"Calendario";
    cal.rememberPassword = g_cfg.rememberPassword;
    cal.enabled = true;
    if (cal.rememberPassword && !cal.username.empty()) {
      LoadStoredPassword(cal.serverUrl, cal.username, cal.password);
    }
    g_calendars.push_back(std::move(cal));
  }
  if (g_defaultCalendar < 0 || g_defaultCalendar >= (int)g_calendars.size()) g_defaultCalendar = 0;
  g_liveCalendars = g_calendars;
  g_liveDefaultCalendar = g_defaultCalendar;
  if (g_cfg.demoMode) EnsureDemoCalendars();
  SyncCfgFromDefaultCalendar();
}

void HideTrayIcon() {
  if (!g_trayVisible) return;
  Shell_NotifyIconW(NIM_DELETE, &g_nid);
  g_trayVisible = false;
  g_trayPinnedForNotify = false;
}

void ShowTrayIcon(bool pinnedForNotify = false) {
  if (!g_main) return;
  if (g_trayVisible) {
    if (pinnedForNotify) g_trayPinnedForNotify = true;
    return;
  }
  ZeroMemory(&g_nid, sizeof(g_nid));
  g_nid.cbSize = sizeof(g_nid);
  g_nid.hWnd = g_main;
  g_nid.uID = 1;
  g_nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
  g_nid.uCallbackMessage = WM_TRAYICON;
  g_nid.hIcon = LoadIconW(g_inst, MAKEINTRESOURCEW(IDI_APP));
  if (!g_nid.hIcon) g_nid.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
  lstrcpynW(g_nid.szTip, L"Cliente CalDAV", ARRAYSIZE(g_nid.szTip));
  if (Shell_NotifyIconW(NIM_ADD, &g_nid)) {
    g_nid.uVersion = NOTIFYICON_VERSION_4;
    Shell_NotifyIconW(NIM_SETVERSION, &g_nid);
    g_trayVisible = true;
    g_trayPinnedForNotify = pinnedForNotify;
  }
}

void SyncTrayForNotifications() {
  if (g_cfg.systemNotifications) {
    ShowTrayIcon(true);
  } else if (g_trayPinnedForNotify && IsWindowVisible(g_main)) {
    HideTrayIcon();
  }
}

void ShowBalloonNotification(const std::wstring& title, const std::wstring& body) {
  // Only the Windows tray / Action Center balloon — no custom in-app toast.
  ShowTrayIcon(true);
  if (!g_trayVisible) return;
  g_nid.uFlags = NIF_INFO | NIF_MESSAGE | NIF_ICON | NIF_TIP;
  g_nid.dwInfoFlags = NIIF_INFO;
  lstrcpynW(g_nid.szInfoTitle, title.c_str(), ARRAYSIZE(g_nid.szInfoTitle));
  lstrcpynW(g_nid.szInfo, body.c_str(), ARRAYSIZE(g_nid.szInfo));
  Shell_NotifyIconW(NIM_MODIFY, &g_nid);
}

void CheckDueAlarms() {
  if (!g_cfg.systemNotifications || !g_connected || g_events.empty()) return;
  auto due = g_alarms.CollectDue(g_events);
  for (const auto& d : due) {
    ShowBalloonNotification(d.title, d.body);
    g_alarms.MarkFired(d.key);
  }
  if (!due.empty()) {
    g_alarms.SaveFired(FiredAlarmsPath());
    if (g_status) {
      std::wstring msg = L"Aviso: " + due.front().title;
      SetWindowTextW(g_status, msg.c_str());
    }
  }
}

void RestoreFromTray() {
  if (!g_main) return;
  if (IsIconic(g_main)) {
    ShowWindow(g_main, SW_RESTORE);
  } else {
    ShowWindow(g_main, SW_SHOW);
  }
  SetForegroundWindow(g_main);
  // Bring to front even if Windows blocks focus steals from tray clicks.
  BringWindowToTop(g_main);
  if (!g_cfg.systemNotifications) {
    HideTrayIcon();
  } else {
    g_trayPinnedForNotify = true;
  }
}

void RequestExit() {
  g_exitRequested = true;
  HideTrayIcon();
  if (g_main) DestroyWindow(g_main);
}

void ShowTrayMenu(const POINT* fromMsg = nullptr) {
  POINT pt{};
  if (fromMsg && (fromMsg->x != 0 || fromMsg->y != 0)) {
    pt = *fromMsg;
  } else {
    GetCursorPos(&pt);
  }
  HMENU menu = CreatePopupMenu();
  AppendMenuW(menu, MF_STRING, IDM_TRAY_RESTORE, L"Restaurar");
  AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(menu, MF_STRING, IDM_TRAY_EXIT, L"Salir");
  SetForegroundWindow(g_main);
  TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, g_main, nullptr);
  DestroyMenu(menu);
  // Required so the menu dismisses correctly when clicking elsewhere.
  PostMessageW(g_main, WM_NULL, 0, 0);
}

void SetStatus(const std::wstring& text) {
  if (g_status) SetWindowTextW(g_status, text.c_str());
}

int SelectedIndex();
void RefreshList();
void Layout(HWND hwnd);
void LoadEvents(bool quiet = false);
void LoadTasks(bool quiet = false);
void SetTaskCompleted(const std::wstring& uid, const std::wstring& calendarId, bool completed);
void EnsureVisibleMonthsLoaded();
std::wstring FormatLoadedRangeLabel();
std::wstring ToLowerCopy(std::wstring s);

void ArmAutoRefreshTimer() {
  if (!g_main) return;
  KillTimer(g_main, IDT_AUTO_REFRESH);
  if (g_cfg.autoRefreshMinutes <= 0) return;
  const UINT ms = (UINT)g_cfg.autoRefreshMinutes * 60u * 1000u;
  SetTimer(g_main, IDT_AUTO_REFRESH, ms, nullptr);
}

void OnAutoRefreshTick() {
  if (!g_connected || g_taskCheckBusy || g_loadingEvents) return;
  if (g_showTasks)
    LoadTasks(true);
  else
    LoadEvents(true);
  SetStatus(L"Actualizado automáticamente.");
}

int FindTaskIndexByUid(const std::wstring& uid, const std::wstring& calendarId = L"") {
  if (uid.empty()) return -1;
  for (int i = 0; i < (int)g_tasks.size(); ++i) {
    if (g_tasks[i].uid != uid) continue;
    if (!calendarId.empty() && g_tasks[i].calendarId != calendarId) continue;
    return i;
  }
  return -1;
}

void QueueTaskCheck(const std::wstring& uid, const std::wstring& calendarId, bool completed) {
  if (!g_main || uid.empty() || g_taskCheckBusy) return;
  g_pendingCheckUid = uid;
  g_pendingCheckCalendarId = calendarId;
  g_pendingCheckCompleted = completed;
  g_taskCheckBusy = true;
  if (!PostMessageW(g_main, WM_TASK_CHECK, 0, 0)) {
    g_taskCheckBusy = false;
    g_pendingCheckUid.clear();
    g_pendingCheckCalendarId.clear();
  }
}

void UpdateListExStyles() {
  if (!g_list) return;
  DWORD ex = LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP | LVS_EX_INFOTIP;
  if (g_showTasks) ex |= LVS_EX_CHECKBOXES;
  ListView_SetExtendedListViewStyle(g_list, ex);
}

int TaskStatusSortKey(const CalendarTask& t) {
  if (t.IsCompleted()) return 3;
  if (IsTaskOverdue(t)) return 2;
  if (t.status == L"IN-PROCESS") return 1;
  if (t.status == L"CANCELLED") return 4;
  return 0;  // pending
}

bool CompareTasksForSort(int ia, int ib) {
  const CalendarTask& a = g_tasks[ia];
  const CalendarTask& b = g_tasks[ib];
  int cmp = 0;
  switch (g_taskSortCol) {
    case 0: {  // title
      std::wstring ta = ToLowerCopy(a.title);
      std::wstring tb = ToLowerCopy(b.title);
      if (ta < tb)
        cmp = -1;
      else if (ta > tb)
        cmp = 1;
      break;
    }
    case 1: {  // due — empty last
      const bool ae = a.dueIso.empty();
      const bool be = b.dueIso.empty();
      if (ae != be)
        cmp = ae ? 1 : -1;
      else if (a.dueIso < b.dueIso)
        cmp = -1;
      else if (a.dueIso > b.dueIso)
        cmp = 1;
      break;
    }
    case 2: {  // status
      const int ka = TaskStatusSortKey(a);
      const int kb = TaskStatusSortKey(b);
      if (ka < kb)
        cmp = -1;
      else if (ka > kb)
        cmp = 1;
      break;
    }
    case 3: {  // priority — 0 undefined last; lower number = higher priority
      const int pa = a.priority <= 0 ? 99 : a.priority;
      const int pb = b.priority <= 0 ? 99 : b.priority;
      if (pa < pb)
        cmp = -1;
      else if (pa > pb)
        cmp = 1;
      break;
    }
    default:
      break;
  }
  if (cmp == 0) {
    if (a.uid < b.uid) cmp = -1;
    else if (a.uid > b.uid) cmp = 1;
  }
  return g_taskSortAsc ? (cmp < 0) : (cmp > 0);
}

void UpdateTaskSortHeaderArrows() {
  if (!g_list || !g_showTasks) return;
  HWND hdr = ListView_GetHeader(g_list);
  if (!hdr) return;
  const int n = Header_GetItemCount(hdr);
  for (int i = 0; i < n; ++i) {
    HDITEMW hi{};
    hi.mask = HDI_FORMAT;
    Header_GetItem(hdr, i, &hi);
    hi.fmt &= ~(HDF_SORTUP | HDF_SORTDOWN);
    if (i == g_taskSortCol) hi.fmt |= (g_taskSortAsc ? HDF_SORTUP : HDF_SORTDOWN);
    Header_SetItem(hdr, i, &hi);
  }
}

void OnTaskColumnClick(int col) {
  if (col < 0 || col > 3) return;
  if (g_taskSortCol == col) {
    g_taskSortAsc = !g_taskSortAsc;
  } else {
    g_taskSortCol = col;
    // Priority: default descending so high priority (1) shows first.
    g_taskSortAsc = (col != 3);
  }
  SaveSettings();
  RefreshList();
}

void FormatDayLabel(const SYSTEMTIME& st, wchar_t* out, size_t cch) {
  swprintf(out, cch, L"%02d/%02d/%04d", st.wDay, st.wMonth, st.wYear);
}

std::wstring FriendlyDayCaption(const SYSTEMTIME& day) {
  SYSTEMTIME today{};
  GetLocalTime(&today);
  today.wHour = today.wMinute = today.wSecond = today.wMilliseconds = 0;
  SYSTEMTIME d = day;
  d.wHour = d.wMinute = d.wSecond = d.wMilliseconds = 0;

  auto dayNum = [](SYSTEMTIME st) -> int {
    st.wHour = 12;
    SYSTEMTIME utc{};
    FILETIME ft{};
    if (!TzSpecificLocalTimeToSystemTime(nullptr, &st, &utc) || !SystemTimeToFileTime(&utc, &ft))
      return (int)st.wYear * 10000 + (int)st.wMonth * 100 + (int)st.wDay;
    ULARGE_INTEGER u{};
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    return (int)(u.QuadPart / (86400ULL * 10000000ULL));
  };
  const int diff = dayNum(d) - dayNum(today);

  SYSTEMTIME noon = d;
  noon.wHour = 12;
  SYSTEMTIME utc{}, local{};
  WORD dow = 0;
  if (TzSpecificLocalTimeToSystemTime(nullptr, &noon, &utc) &&
      SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local)) {
    dow = local.wDayOfWeek;
  }
  static const wchar_t* names[] = {L"domingo", L"lunes", L"martes", L"miércoles",
                                   L"jueves",  L"viernes", L"sábado"};
  const wchar_t* wd = (dow <= 6) ? names[dow] : L"";

  wchar_t dateBuf[32];
  FormatDayLabel(d, dateBuf, 32);
  if (diff == 0) return std::wstring(L"Hoy · ") + dateBuf;
  if (diff == 1) return std::wstring(L"Mañana · ") + dateBuf;
  if (diff == -1) return std::wstring(L"Ayer · ") + dateBuf;
  return std::wstring(wd) + L" · " + dateBuf;
}

std::wstring ToLowerCopy(std::wstring s) {
  if (!s.empty()) CharLowerBuffW(s.data(), (DWORD)s.size());
  return s;
}

bool MatchesSearch(const std::wstring& haystack) {
  if (g_searchText.empty()) return true;
  return ToLowerCopy(haystack).find(g_searchText) != std::wstring::npos;
}

void UpdateWindowChrome() {
  if (!g_main) return;
  std::wstring title = L"Cliente CalDAV";
  if (g_connected) {
    title += g_showTasks ? L" — Tareas" : L" — Eventos";
    if (g_cfg.demoMode)
      title += L" · demo";
    else if (EnabledCalendarCount() > 1)
      title += L" · " + std::to_wstring(EnabledCalendarCount()) + L" calendarios";
    else if (!g_cfg.username.empty())
      title += L" · " + g_cfg.username;
  } else {
    title += L" — No conectado";
  }
  SetWindowTextW(g_main, title.c_str());
  if (HWND connect = GetDlgItem(g_main, IDC_BTN_CONNECT)) {
    SetWindowTextW(connect, g_connected ? L"Calendarios…" : L"Conectar…");
  }
}

void UpdateEmptyHint(int visibleCount) {
  if (!g_emptyHint) return;
  if (visibleCount > 0) {
    ShowWindow(g_emptyHint, SW_HIDE);
    return;
  }
  std::wstring tip;
  if (!g_connected) {
    tip = L"Pulse Conectar… o active el modo demo para empezar.";
  } else if (!g_searchText.empty()) {
    tip = L"Ningún resultado para la búsqueda. Pruebe otro texto o borre el filtro.";
  } else if (g_showTasks) {
    tip = g_showCompletedTasks ? L"No hay tareas."
                               : L"No hay tareas pendientes. Pulse «Nueva tarea» o «Ver hechas».";
  } else if (g_loadedRangeValid) {
    wchar_t a[16]{}, b[16]{};
    swprintf(a, 16, L"%02d/%02d/%04d", g_loadedStart.wDay, g_loadedStart.wMonth, g_loadedStart.wYear);
    swprintf(b, 16, L"%02d/%02d/%04d", g_loadedEnd.wDay, g_loadedEnd.wMonth, g_loadedEnd.wYear);
    tip = L"No hay eventos en el periodo cargado (";
    tip += a;
    tip += L" – ";
    tip += b;
    tip += L"). Navegue el calendario para cargar otro mes, o pulse «Nuevo evento» / «Ver pasados».";
  } else {
    tip = L"No hay próximos eventos. Pulse «Nuevo evento» o «Ver pasados».";
  }
  SetWindowTextW(g_emptyHint, tip.c_str());
  ShowWindow(g_emptyHint, SW_SHOW);
}

void UpdateListHeader(int visibleCount = -1) {
  if (!g_listHeader) return;
  std::wstring text;
  if (g_showTasks) {
    text = g_showCompletedTasks ? L"Tareas (incl. completadas)" : L"Tareas pendientes";
  } else {
    text = g_showPastEvents ? L"Eventos (incl. pasados)" : L"Próximos eventos";
  }
  if (!g_searchText.empty()) text += L" · filtrado";
  if (visibleCount >= 0) {
    text += L" · ";
    text += std::to_wstring(visibleCount);
    if (g_showTasks)
      text += visibleCount == 1 ? L" tarea" : L" tareas";
    else
      text += visibleCount == 1 ? L" evento" : L" eventos";
  }
  if (!g_showTasks && g_loadedRangeValid) {
    wchar_t a[16]{}, b[16]{};
    swprintf(a, 16, L"%02d/%02d/%04d", g_loadedStart.wDay, g_loadedStart.wMonth, g_loadedStart.wYear);
    swprintf(b, 16, L"%02d/%02d/%04d", g_loadedEnd.wDay, g_loadedEnd.wMonth, g_loadedEnd.wYear);
    text += L" · cargado ";
    text += a;
    text += L"–";
    text += b;
  }
  SetWindowTextW(g_listHeader, text.c_str());

  if (HWND sub = g_main ? GetDlgItem(g_main, IDC_CAL_SUBTITLE) : nullptr) {
    if (g_showTasks) {
      SetWindowTextW(sub, L"");
    } else {
      std::wstring subText = L"Seleccionado: ";
      subText += FriendlyDayCaption(g_selectedDay);
      SetWindowTextW(sub, subText.c_str());
    }
  }
  if (g_calLegend) InvalidateRect(g_calLegend, nullptr, TRUE);
}

void DrawCalendarLegend(const DRAWITEMSTRUCT* dis) {
  if (!dis) return;
  HDC hdc = dis->hDC;
  RECT rc = dis->rcItem;
  FillRect(hdc, &rc, GetSysColorBrush(COLOR_BTNFACE));
  if (!ShowCalendarColors()) return;
  HFONT old = nullptr;
  if (g_contentFont) old = (HFONT)SelectObject(hdc, g_contentFont);
  SetBkMode(hdc, TRANSPARENT);
  SetTextColor(hdc, GetSysColor(COLOR_WINDOWTEXT));
  int x = rc.left;
  const int chip = 12;
  const int y = rc.top + ((rc.bottom - rc.top) - chip) / 2;
  for (const auto& cal : g_calendars) {
    if (!cal.enabled) continue;
    const int colorIdx = CalendarColorIndex(cal.id);
    HBRUSH brush = CreateSolidBrush(CalendarAccentColor(colorIdx));
    RECT chipRc{x, y, x + chip, y + chip};
    FillRect(hdc, &chipRc, brush);
    DeleteObject(brush);
    x += chip + 4;
    SIZE sz{};
    GetTextExtentPoint32W(hdc, cal.displayName.c_str(), (int)cal.displayName.size(), &sz);
    RECT textRc{x, rc.top, x + sz.cx + 2, rc.bottom};
    DrawTextW(hdc, cal.displayName.c_str(), -1, &textRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    x += sz.cx + 14;
    if (x > rc.right - 20) break;
  }
  if (old) SelectObject(hdc, old);
}

void UpdateActionButtons() {
  if (!g_main) return;
  const int idx = SelectedIndex();
  const bool sel = idx >= 0;
  EnableWindow(GetDlgItem(g_main, IDC_BTN_EDIT), sel);
  EnableWindow(GetDlgItem(g_main, IDC_BTN_DELETE), sel);
  EnableWindow(GetDlgItem(g_main, IDC_BTN_COMPLETE), sel && g_showTasks);
  EnableWindow(GetDlgItem(g_main, IDC_BTN_NEW), g_connected);
  EnableWindow(GetDlgItem(g_main, IDC_BTN_REFRESH), TRUE);
  if (HWND complete = GetDlgItem(g_main, IDC_BTN_COMPLETE)) {
    if (g_showTasks && sel && idx < (int)g_tasks.size() && g_tasks[idx].IsCompleted())
      SetWindowTextW(complete, L"Reabrir");
    else
      SetWindowTextW(complete, L"Completar");
  }
}

void UpdateModeButtons() {
  if (!g_main) return;
  CheckDlgButton(g_main, IDC_BTN_EVENTS, g_showTasks ? BST_UNCHECKED : BST_CHECKED);
  CheckDlgButton(g_main, IDC_BTN_TASKS, g_showTasks ? BST_CHECKED : BST_UNCHECKED);

  HWND past = GetDlgItem(g_main, IDC_BTN_PAST);
  HWND complete = GetDlgItem(g_main, IDC_BTN_COMPLETE);
  HWND neu = GetDlgItem(g_main, IDC_BTN_NEW);
  HWND clearDay = GetDlgItem(g_main, IDC_BTN_CLEAR_DAY);
  HWND today = GetDlgItem(g_main, IDC_BTN_TODAY);
  HWND prev = GetDlgItem(g_main, IDC_BTN_PREV_DAY);
  HWND next = GetDlgItem(g_main, IDC_BTN_NEXT_DAY);
  if (g_showTasks) {
    if (past) SetWindowTextW(past, g_showCompletedTasks ? L"Ocultar hechas" : L"Ver hechas");
    if (neu) SetWindowTextW(neu, L"Nueva tarea");
    if (complete) ShowWindow(complete, SW_SHOW);
    if (g_monthcal) ShowWindow(g_monthcal, SW_HIDE);
    if (clearDay) ShowWindow(clearDay, SW_HIDE);
    if (today) ShowWindow(today, SW_HIDE);
    if (prev) ShowWindow(prev, SW_HIDE);
    if (next) ShowWindow(next, SW_HIDE);
  } else {
    if (past) SetWindowTextW(past, g_showPastEvents ? L"Ocultar pasados" : L"Ver pasados");
    if (neu) SetWindowTextW(neu, L"Nuevo evento");
    if (complete) ShowWindow(complete, SW_HIDE);
    if (g_monthcal) ShowWindow(g_monthcal, SW_SHOW);
    if (today) ShowWindow(today, SW_SHOW);
    if (prev) ShowWindow(prev, SW_SHOW);
    if (next) ShowWindow(next, SW_SHOW);
    if (clearDay) ShowWindow(clearDay, SW_HIDE);
  }
  UpdateWindowChrome();
  UpdateActionButtons();
}

int LocalYmd(const SYSTEMTIME& st) {
  return (int)st.wYear * 10000 + (int)st.wMonth * 100 + (int)st.wDay;
}

SYSTEMTIME AddLocalDays(SYSTEMTIME st, int days) {
  st.wHour = 12;  // noon avoids DST edge cases when stepping calendar days
  st.wMinute = 0;
  st.wSecond = 0;
  st.wMilliseconds = 0;
  SYSTEMTIME utc{};
  FILETIME ft{};
  if (!TzSpecificLocalTimeToSystemTime(nullptr, &st, &utc) || !SystemTimeToFileTime(&utc, &ft)) {
    return st;
  }
  ULARGE_INTEGER u{};
  u.LowPart = ft.dwLowDateTime;
  u.HighPart = ft.dwHighDateTime;
  u.QuadPart += (LONGLONG)days * 86400ULL * 10000000ULL;
  ft.dwLowDateTime = u.LowPart;
  ft.dwHighDateTime = u.HighPart;
  SYSTEMTIME utc2{}, local{};
  FileTimeToSystemTime(&ft, &utc2);
  SystemTimeToTzSpecificLocalTime(nullptr, &utc2, &local);
  local.wHour = local.wMinute = local.wSecond = local.wMilliseconds = 0;
  return local;
}

bool EventOverlapsLocalDay(const CalendarEvent& ev, const SYSTEMTIME& day) {
  SYSTEMTIME startLocal{};
  bool hasTime = false;
  if (!IsoToLocalSystemTime(ev.startIso, startLocal, hasTime)) return false;
  SYSTEMTIME endLocal = startLocal;
  if (!ev.endIso.empty()) IsoToLocalSystemTime(ev.endIso, endLocal, hasTime);

  startLocal.wHour = startLocal.wMinute = startLocal.wSecond = startLocal.wMilliseconds = 0;
  endLocal.wHour = endLocal.wMinute = endLocal.wSecond = endLocal.wMilliseconds = 0;

  // All-day DTEND is exclusive (midnight after last day).
  if (ev.allDay && LocalYmd(endLocal) > LocalYmd(startLocal)) {
    endLocal = AddLocalDays(endLocal, -1);
  }

  const int d = LocalYmd(day);
  return LocalYmd(startLocal) <= d && d <= LocalYmd(endLocal);
}

void FillDayState(NMDAYSTATE* nds) {
  if (!nds || !nds->prgDayState) return;
  for (int m = 0; m < nds->cDayState; ++m) nds->prgDayState[m] = 0;

  for (int monthIdx = 0; monthIdx < nds->cDayState; ++monthIdx) {
    SYSTEMTIME month = nds->stStart;
    month.wDay = 1;
    month.wHour = month.wMinute = month.wSecond = month.wMilliseconds = 0;
    int mon = (int)nds->stStart.wMonth + monthIdx;
    int year = (int)nds->stStart.wYear;
    while (mon > 12) {
      mon -= 12;
      year++;
    }
    month.wMonth = (WORD)mon;
    month.wYear = (WORD)year;

    MONTHDAYSTATE state = 0;
    for (const auto& ev : g_events) {
      SYSTEMTIME s{}, e{};
      bool ht = false;
      if (!IsoToLocalSystemTime(ev.startIso, s, ht)) continue;
      e = s;
      if (!ev.endIso.empty()) IsoToLocalSystemTime(ev.endIso, e, ht);
      s.wHour = s.wMinute = s.wSecond = s.wMilliseconds = 0;
      e.wHour = e.wMinute = e.wSecond = e.wMilliseconds = 0;
      if (ev.allDay && LocalYmd(e) > LocalYmd(s)) e = AddLocalDays(e, -1);

      SYSTEMTIME d = s;
      for (int guard = 0; guard < 400; ++guard) {
        if (d.wYear == month.wYear && d.wMonth == month.wMonth && d.wDay >= 1 && d.wDay <= 31) {
          state |= (MONTHDAYSTATE)(1u << (d.wDay - 1));
        }
        if (LocalYmd(d) >= LocalYmd(e)) break;
        d = AddLocalDays(d, 1);
      }
    }
    nds->prgDayState[monthIdx] = state;
  }
}

void UpdateMonthCalDayState() {
  if (!g_monthcal || g_showTasks) return;
  SYSTEMTIME bounds[2]{};
  const int nMonths =
      (int)SendMessageW(g_monthcal, MCM_GETMONTHRANGE, GMR_DAYSTATE, (LPARAM)bounds);
  if (nMonths <= 0 || nMonths > 16) return;
  std::vector<MONTHDAYSTATE> states((size_t)nMonths, (MONTHDAYSTATE)0);
  NMDAYSTATE nds{};
  nds.stStart = bounds[0];
  nds.cDayState = nMonths;
  nds.prgDayState = states.data();
  FillDayState(&nds);
  MonthCal_SetDayState(g_monthcal, nMonths, states.data());
}

void SetupListColumns() {
  if (!g_list) return;
  UpdateListExStyles();
  while (ListView_DeleteColumn(g_list, 0)) {
  }
  LVCOLUMNW col{};
  col.mask = LVCF_TEXT | LVCF_WIDTH;
  if (g_showTasks) {
    col.pszText = (LPWSTR)L"Título";
    col.cx = 260;
    ListView_InsertColumn(g_list, 0, &col);
    col.pszText = (LPWSTR)L"Vencimiento";
    col.cx = 150;
    ListView_InsertColumn(g_list, 1, &col);
    col.pszText = (LPWSTR)L"Estado";
    col.cx = 120;
    ListView_InsertColumn(g_list, 2, &col);
    col.pszText = (LPWSTR)L"Prioridad";
    col.cx = 90;
    ListView_InsertColumn(g_list, 3, &col);
  } else {
    col.pszText = (LPWSTR)L"Título";
    col.cx = 220;
    ListView_InsertColumn(g_list, 0, &col);
    col.pszText = (LPWSTR)L"Inicio";
    col.cx = 140;
    ListView_InsertColumn(g_list, 1, &col);
    col.pszText = (LPWSTR)L"Fin";
    col.cx = 140;
    ListView_InsertColumn(g_list, 2, &col);
    col.pszText = (LPWSTR)L"Lugar";
    col.cx = 140;
    ListView_InsertColumn(g_list, 3, &col);
    col.pszText = (LPWSTR)L"Avisos";
    col.cx = 100;
    ListView_InsertColumn(g_list, 4, &col);
  }
}

std::wstring TaskStatusLabel(const CalendarTask& t) {
  if (t.IsCompleted()) return L"Completada";
  if (IsTaskOverdue(t)) return L"Vencida";
  if (t.status == L"IN-PROCESS")
    return L"En curso (" + std::to_wstring(t.percentComplete) + L"%)";
  if (t.status == L"CANCELLED") return L"Cancelada";
  return L"Pendiente";
}

std::wstring TaskPriorityLabel(int p) {
  if (p <= 0) return L"—";
  if (p <= 3) return L"Alta";
  if (p <= 6) return L"Media";
  return L"Baja";
}

void RememberSelectionUid() {
  const int idx = SelectedIndex();
  if (idx < 0) {
    g_selectedUid.clear();
    g_selectedCalendarId.clear();
    return;
  }
  if (g_showTasks) {
    g_selectedUid = g_tasks[idx].uid;
    g_selectedCalendarId = g_tasks[idx].calendarId;
  } else {
    g_selectedUid = g_events[idx].uid;
    g_selectedCalendarId = g_events[idx].calendarId;
  }
}

void RestoreSelectionUid() {
  if (g_selectedUid.empty() || !g_list) return;
  const int n = ListView_GetItemCount(g_list);
  for (int row = 0; row < n; ++row) {
    LVITEMW item{};
    item.mask = LVIF_PARAM;
    item.iItem = row;
    if (!ListView_GetItem(g_list, &item)) continue;
    const int idx = (int)item.lParam;
    const std::wstring* uid = nullptr;
    const std::wstring* calId = nullptr;
    if (g_showTasks) {
      if (idx >= 0 && idx < (int)g_tasks.size()) {
        uid = &g_tasks[idx].uid;
        calId = &g_tasks[idx].calendarId;
      }
    } else if (idx >= 0 && idx < (int)g_events.size()) {
      uid = &g_events[idx].uid;
      calId = &g_events[idx].calendarId;
    }
    if (uid && *uid == g_selectedUid &&
        (g_selectedCalendarId.empty() || (calId && *calId == g_selectedCalendarId))) {
      ListView_SetItemState(g_list, row, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
      ListView_EnsureVisible(g_list, row, FALSE);
      return;
    }
  }
}

void ReadSearchText() {
  g_searchText.clear();
  if (!g_searchEdit) return;
  wchar_t buf[256]{};
  GetWindowTextW(g_searchEdit, buf, 256);
  g_searchText = ToLowerCopy(buf);
  // Trim spaces
  while (!g_searchText.empty() && g_searchText.front() == L' ') g_searchText.erase(g_searchText.begin());
  while (!g_searchText.empty() && g_searchText.back() == L' ') g_searchText.pop_back();
}

void RefreshList() {
  const bool prevIgnoreCheck = g_ignoreCheckNotify;
  g_ignoreCheckNotify = true;
  RememberSelectionUid();
  ListView_DeleteAllItems(g_list);
  UpdateModeButtons();
  ReadSearchText();
  int row = 0;
  int visible = 0;
  int hidden = 0;

  if (g_showTasks) {
    std::vector<int> indices;
    indices.reserve(g_tasks.size());
    for (int i = 0; i < (int)g_tasks.size(); ++i) {
      const auto& t = g_tasks[i];
      if (t.IsCompleted() && !g_showCompletedTasks) {
        ++hidden;
        continue;
      }
      if (!MatchesSearch(t.title + L" " + t.description + L" " + t.calendarName)) continue;
      indices.push_back(i);
    }
    std::sort(indices.begin(), indices.end(), CompareTasksForSort);

    for (int i : indices) {
      const auto& t = g_tasks[i];
      LVITEMW item{};
      item.mask = LVIF_TEXT | LVIF_PARAM;
      item.iItem = row;
      item.pszText = const_cast<LPWSTR>(t.title.c_str());
      item.lParam = i;
      ListView_InsertItem(g_list, &item);
      std::wstring due =
          t.dueIso.empty() ? L"—" : FormatFriendlyDate(t.dueIso, t.dueAllDay);
      std::wstring st = TaskStatusLabel(t);
      std::wstring pr = TaskPriorityLabel(t.priority);
      ListView_SetItemText(g_list, row, 1, const_cast<LPWSTR>(due.c_str()));
      ListView_SetItemText(g_list, row, 2, const_cast<LPWSTR>(st.c_str()));
      ListView_SetItemText(g_list, row, 3, const_cast<LPWSTR>(pr.c_str()));
      ListView_SetCheckState(g_list, row, t.IsCompleted());
      ++row;
      ++visible;
    }
    UpdateTaskSortHeaderArrows();
    UpdateListHeader(visible);
    UpdateEmptyHint(visible);
    RestoreSelectionUid();
    UpdateActionButtons();
    if (g_connected) {
      std::wstring msg = std::to_wstring(visible) + L" tareas";
      if (!g_showCompletedTasks && hidden > 0)
        msg += L" (ocultas " + std::to_wstring(hidden) + L" completadas)";
      if (!g_searchText.empty()) msg += L" · búsqueda activa";
      SetStatus(msg);
    }
    g_ignoreCheckNotify = prevIgnoreCheck;
    return;
  }

  int truncated = 0;
  for (int i = 0; i < (int)g_events.size(); ++i) {
    const auto& ev = g_events[i];
    const bool past = IsEventBeforeToday(ev);
    if (past && !g_showPastEvents) {
      ++hidden;
      continue;
    }
    if (!MatchesSearch(ev.title + L" " + ev.location + L" " + ev.description + L" " +
                       ev.calendarName))
      continue;
    if (visible >= kMaxVisibleEvents) {
      ++truncated;
      continue;
    }
    LVITEMW item{};
    item.mask = LVIF_TEXT | LVIF_PARAM;
    item.iItem = row;
    item.pszText = const_cast<LPWSTR>(ev.title.c_str());
    item.lParam = i;
    ListView_InsertItem(g_list, &item);

    std::wstring start = FormatFriendlyDate(ev.startIso, ev.allDay);
    std::wstring end = FormatFriendlyDate(ev.endIso, ev.allDay);
    ListView_SetItemText(g_list, row, 1, const_cast<LPWSTR>(start.c_str()));
    ListView_SetItemText(g_list, row, 2, const_cast<LPWSTR>(end.c_str()));
    ListView_SetItemText(g_list, row, 3, const_cast<LPWSTR>(ev.location.c_str()));
    std::wstring avisos =
        ev.alarms.empty() ? L"—" : (std::to_wstring(ev.alarms.size()) + L" aviso(s)");
    ListView_SetItemText(g_list, row, 4, const_cast<LPWSTR>(avisos.c_str()));
    ++row;
    ++visible;
  }
  UpdateMonthCalDayState();
  UpdateListHeader(visible);
  UpdateEmptyHint(visible);
  RestoreSelectionUid();
  UpdateActionButtons();
  if (g_connected) {
    std::wstring msg = std::to_wstring(visible) + L" eventos";
    if (truncated > 0)
      msg += L" (límite " + std::to_wstring(kMaxVisibleEvents) + L", +" +
             std::to_wstring(truncated) + L" no mostrados)";
    else if (!g_showPastEvents && hidden > 0)
      msg += L" (ocultos " + std::to_wstring(hidden) + L" pasados)";
    else if (g_showPastEvents)
      msg += L" (incl. pasados)";
    if (!g_searchText.empty()) msg += L" · búsqueda activa";
    if (g_loadedRangeValid) {
      msg += L" · cargado ";
      msg += FormatLoadedRangeLabel();
    }
    SetStatus(msg);
  }
  g_ignoreCheckNotify = prevIgnoreCheck;
}

std::wstring FormatUtcRangeBound(const SYSTEMTIME& localDay, bool endOfDay) {
  SYSTEMTIME local = localDay;
  local.wHour = endOfDay ? 23 : 0;
  local.wMinute = endOfDay ? 59 : 0;
  local.wSecond = endOfDay ? 59 : 0;
  local.wMilliseconds = 0;
  SYSTEMTIME utc{};
  if (!TzSpecificLocalTimeToSystemTime(nullptr, &local, &utc)) utc = local;
  wchar_t buf[40];
  swprintf(buf, 40, L"%04d-%02d-%02dT%02d:%02d:%02dZ", utc.wYear, utc.wMonth, utc.wDay, utc.wHour,
           utc.wMinute, utc.wSecond);
  return buf;
}

std::wstring FormatLoadedRangeLabel() {
  if (!g_loadedRangeValid) return L"";
  wchar_t buf[64];
  swprintf(buf, 64, L"%02d/%02d/%04d–%02d/%02d/%04d", g_loadedStart.wDay, g_loadedStart.wMonth,
           g_loadedStart.wYear, g_loadedEnd.wDay, g_loadedEnd.wMonth, g_loadedEnd.wYear);
  return buf;
}

void ResetLoadedEventRange() {
  SYSTEMTIME today{};
  GetLocalTime(&today);
  today.wHour = today.wMinute = today.wSecond = today.wMilliseconds = 0;
  g_loadedStart = AddLocalDays(today, -kDefaultPastDays);
  g_loadedEnd = AddLocalDays(today, kDefaultFutureDays);
  g_loadedRangeValid = true;
}

bool GetVisibleCalendarSpan(SYSTEMTIME& first, SYSTEMTIME& last) {
  first = {};
  last = {};
  if (g_monthcal) {
    SYSTEMTIME bounds[2]{};
    const int nMonths =
        (int)SendMessageW(g_monthcal, MCM_GETMONTHRANGE, GMR_DAYSTATE, (LPARAM)bounds);
    if (nMonths > 0) {
      first = bounds[0];
      last = bounds[1];
      first.wHour = first.wMinute = first.wSecond = first.wMilliseconds = 0;
      last.wHour = last.wMinute = last.wSecond = last.wMilliseconds = 0;
      return first.wYear >= 1970 && last.wYear >= 1970;
    }
  }
  if (g_selectedDay.wYear >= 1970) {
    first = g_selectedDay;
    first.wDay = 1;
    last = first;
    SYSTEMTIME next = first;
    next.wMonth = (WORD)(next.wMonth == 12 ? 1 : next.wMonth + 1);
    if (first.wMonth == 12) next.wYear++;
    last = AddLocalDays(next, -1);
    return true;
  }
  return false;
}

void ExpandLoadedRangeToVisibleMonths() {
  SYSTEMTIME visStart{}, visEnd{};
  if (!GetVisibleCalendarSpan(visStart, visEnd)) return;
  if (!g_loadedRangeValid) ResetLoadedEventRange();
  if (LocalYmd(visStart) < LocalYmd(g_loadedStart)) g_loadedStart = visStart;
  if (LocalYmd(visEnd) > LocalYmd(g_loadedEnd)) g_loadedEnd = visEnd;
}

void ExpandLoadedRangeToLocalDay(SYSTEMTIME day) {
  day.wHour = day.wMinute = day.wSecond = day.wMilliseconds = 0;
  if (day.wYear < 1970) return;
  if (!g_loadedRangeValid) ResetLoadedEventRange();
  if (LocalYmd(day) < LocalYmd(g_loadedStart)) g_loadedStart = day;
  if (LocalYmd(day) > LocalYmd(g_loadedEnd)) g_loadedEnd = day;
}

void ExpandLoadedRangeToEvent(const CalendarEvent& ev) {
  SYSTEMTIME startLocal{}, endLocal{};
  bool hasTime = false;
  if (!IsoToLocalSystemTime(ev.startIso, startLocal, hasTime)) return;
  endLocal = startLocal;
  if (!ev.endIso.empty()) IsoToLocalSystemTime(ev.endIso, endLocal, hasTime);
  ExpandLoadedRangeToLocalDay(startLocal);
  ExpandLoadedRangeToLocalDay(endLocal);
}

std::wstring RangeStart() {
  if (!g_loadedRangeValid) ResetLoadedEventRange();
  return FormatUtcRangeBound(g_loadedStart, false);
}

std::wstring RangeEnd() {
  if (!g_loadedRangeValid) ResetLoadedEventRange();
  return FormatUtcRangeBound(g_loadedEnd, true);
}

bool CalendarItemVisible(const std::wstring& calendarId) {
  if (calendarId.empty()) return true;
  CalendarAccount* cal = CalendarById(calendarId);
  return !cal || cal->enabled;
}

ConnectionConfig ConfigForItem(const std::wstring& calendarId) {
  if (CalendarAccount* cal = CalendarById(calendarId)) return ConfigForAccount(*cal);
  if (CalendarAccount* cal = DefaultCalendarAccount()) return ConfigForAccount(*cal);
  return g_cfg;
}

void LoadTasks(bool quiet) {
  try {
    g_tasks.clear();
    std::wstring errors;
    if (g_cfg.demoMode) {
      if (!g_demo) g_demo = std::make_unique<DemoStore>();
      for (auto& t : g_demo->ListTasks()) {
        if (CalendarItemVisible(t.calendarId)) g_tasks.push_back(std::move(t));
      }
    } else {
      for (const auto& cal : g_calendars) {
        if (!cal.enabled) continue;
        auto cfg = ConfigForAccount(cal);
        auto tasks = g_client.ListTasks(cfg);
        if (tasks.empty() && !g_client.LastError().empty()) {
          if (!errors.empty()) errors += L"\n";
          errors += cal.displayName + L": " + g_client.LastError();
        }
        for (auto& t : tasks) {
          t.calendarId = cal.id;
          t.calendarName = cal.displayName;
          g_tasks.push_back(std::move(t));
        }
      }
      if (!quiet && g_tasks.empty() && !errors.empty()) {
        MessageBoxW(g_main, errors.c_str(), L"Tareas", MB_ICONINFORMATION);
      }
    }
    RefreshList();
  } catch (const std::exception& ex) {
    if (!quiet) MessageBoxA(g_main, ex.what(), "Error al cargar tareas", MB_ICONERROR);
  }
}

void LoadEvents(bool quiet) {
  if (g_loadingEvents) return;
  g_loadingEvents = true;
  try {
    if (!g_loadedRangeValid) ResetLoadedEventRange();
    ExpandLoadedRangeToVisibleMonths();
    if (g_cfg.demoMode) {
      if (!g_demo) g_demo = std::make_unique<DemoStore>();
      g_events.clear();
      g_tasks.clear();
      for (auto& ev : g_demo->List()) {
        if (CalendarItemVisible(ev.calendarId)) g_events.push_back(std::move(ev));
      }
      for (auto& t : g_demo->ListTasks()) {
        if (CalendarItemVisible(t.calendarId)) g_tasks.push_back(std::move(t));
      }
      SetStatus(L"Modo demo — " + std::to_wstring(g_events.size()) + L" eventos / " +
                std::to_wstring(g_tasks.size()) + L" tareas · " +
                std::to_wstring(EnabledCalendarCount()) + L" calendarios · cargado " +
                FormatLoadedRangeLabel() + L".");
    } else {
      g_events.clear();
      g_tasks.clear();
      std::wstring errors;
      for (const auto& cal : g_calendars) {
        if (!cal.enabled) continue;
        auto cfg = ConfigForAccount(cal);
        auto events = g_client.ListEvents(cfg, RangeStart(), RangeEnd());
        if (events.empty() && !g_client.LastError().empty()) {
          if (!errors.empty()) errors += L"\n";
          errors += cal.displayName + L": " + g_client.LastError();
        }
        for (auto& ev : events) {
          ev.calendarId = cal.id;
          ev.calendarName = cal.displayName;
          g_events.push_back(std::move(ev));
        }
        auto tasks = g_client.ListTasks(cfg);
        for (auto& t : tasks) {
          t.calendarId = cal.id;
          t.calendarName = cal.displayName;
          g_tasks.push_back(std::move(t));
        }
      }
      std::sort(g_events.begin(), g_events.end(),
                [](const CalendarEvent& a, const CalendarEvent& b) { return a.startIso < b.startIso; });
      if (g_events.empty() && !g_showTasks) {
        std::wstring msg = errors;
        if (msg.empty()) {
          msg = L"No hay eventos en el periodo cargado (";
          msg += FormatLoadedRangeLabel();
          msg += L") en los calendarios visibles.\n\nNavegue el calendario a otro mes para ampliar la carga.";
        }
        if (!quiet) MessageBoxW(g_main, msg.c_str(), L"Sin eventos", MB_ICONINFORMATION);
        SetStatus(L"0 eventos · cargado " + FormatLoadedRangeLabel());
      } else {
        SetStatus(std::to_wstring(EnabledCalendarCount()) + L" calendarios — " +
                  std::to_wstring(g_events.size()) + L" eventos / " +
                  std::to_wstring(g_tasks.size()) + L" tareas · cargado " +
                  FormatLoadedRangeLabel() + L".");
        if (!quiet && !errors.empty()) {
          MessageBoxW(g_main, errors.c_str(), L"Algunos calendarios no se pudieron cargar",
                      MB_ICONWARNING);
        }
      }
    }
    RefreshList();
    CheckDueAlarms();
  } catch (const std::exception& ex) {
    if (!quiet) MessageBoxA(g_main, ex.what(), "Error", MB_ICONERROR);
  }
  g_loadingEvents = false;
}

void EnsureVisibleMonthsLoaded() {
  if (!g_connected || g_showTasks || g_loadingEvents) return;
  SYSTEMTIME visStart{}, visEnd{};
  if (!GetVisibleCalendarSpan(visStart, visEnd)) return;
  if (g_loadedRangeValid && LocalYmd(visStart) >= LocalYmd(g_loadedStart) &&
      LocalYmd(visEnd) <= LocalYmd(g_loadedEnd)) {
    return;
  }
  LoadEvents(true);
}

int SelectedIndex() {
  int row = ListView_GetNextItem(g_list, -1, LVNI_SELECTED);
  if (row < 0) return -1;
  LVITEMW item{};
  item.mask = LVIF_PARAM;
  item.iItem = row;
  if (!ListView_GetItem(g_list, &item)) return -1;
  const int idx = (int)item.lParam;
  const int n = g_showTasks ? (int)g_tasks.size() : (int)g_events.size();
  if (idx < 0 || idx >= n) return -1;
  return idx;
}

void TogglePastEvents() {
  if (g_showTasks) {
    g_showCompletedTasks = !g_showCompletedTasks;
  } else {
    g_showPastEvents = !g_showPastEvents;
  }
  RefreshList();
}

void SwitchView(bool tasks) {
  if (g_showTasks == tasks) {
    UpdateModeButtons();
    return;
  }
  // Enabling LVS_EX_CHECKBOXES while event rows are still in the list fires
  // LVN_ITEMCHANGED. Those notices must not be treated as task toggles.
  const bool prevIgnoreCheck = g_ignoreCheckNotify;
  g_ignoreCheckNotify = true;
  g_showTasks = tasks;
  SetupListColumns();
  UpdateModeButtons();
  RefreshList();
  g_ignoreCheckNotify = prevIgnoreCheck;
  if (g_main) Layout(g_main);
  if (!g_showTasks) EnsureVisibleMonthsLoaded();
}

void ClearSearchFilter() {
  if (g_searchEdit) SetWindowTextW(g_searchEdit, L"");
  g_searchText.clear();
  RefreshList();
}

void UpdateCalendarSelectionChrome() {
  const int n = g_list ? ListView_GetItemCount(g_list) : -1;
  UpdateListHeader(n);
}

void GoToToday() {
  SYSTEMTIME st{};
  GetLocalTime(&st);
  st.wHour = st.wMinute = st.wSecond = st.wMilliseconds = 0;
  g_selectedDay = st;
  if (g_monthcal) MonthCal_SetCurSel(g_monthcal, &g_selectedDay);
  UpdateCalendarSelectionChrome();
  EnsureVisibleMonthsLoaded();
}

void ShiftSelectedDay(int deltaDays) {
  g_selectedDay = AddLocalDays(g_selectedDay, deltaDays);
  if (g_monthcal) MonthCal_SetCurSel(g_monthcal, &g_selectedDay);
  UpdateCalendarSelectionChrome();
  EnsureVisibleMonthsLoaded();
}

void OnCalendarDaySelected() {
  if (!g_monthcal) return;
  SYSTEMTIME st{};
  if (!MonthCal_GetCurSel(g_monthcal, &st)) return;
  st.wHour = st.wMinute = st.wSecond = st.wMilliseconds = 0;
  g_selectedDay = st;
  // Selection only prefills «Nuevo evento»; the list keeps all upcoming events.
  UpdateCalendarSelectionChrome();
  EnsureVisibleMonthsLoaded();
}

void SyncConnectDemoFields(HWND hwnd) {
  const bool demo = IsDlgButtonChecked(hwnd, IDC_DEMO) == BST_CHECKED;
  EnableWindow(GetDlgItem(hwnd, IDC_URL), !demo);
  EnableWindow(GetDlgItem(hwnd, IDC_USER), !demo);
  EnableWindow(GetDlgItem(hwnd, IDC_PASS), !demo);
  EnableWindow(GetDlgItem(hwnd, IDC_REMEMBER_PASS), !demo);
}

void AddButtonTooltip(HWND btn, const wchar_t* text) {
  if (!g_tooltips || !btn || !text) return;
  TOOLINFOW ti{};
  ti.cbSize = sizeof(ti);
  ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
  ti.hwnd = g_main;
  ti.uId = (UINT_PTR)btn;
  ti.lpszText = const_cast<LPWSTR>(text);
  SendMessageW(g_tooltips, TTM_ADDTOOLW, 0, (LPARAM)&ti);
}

void ShowListContextMenu() {
  POINT pt{};
  GetCursorPos(&pt);
  const bool sel = SelectedIndex() >= 0;
  HMENU menu = CreatePopupMenu();
  AppendMenuW(menu, MF_STRING, IDM_CTX_NEW, g_showTasks ? L"Nueva tarea\tCtrl+N" : L"Nuevo evento\tCtrl+N");
  AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(menu, MF_STRING | (sel ? 0 : MF_GRAYED), IDM_CTX_EDIT, L"Editar\tEntrar");
  if (g_showTasks) {
    AppendMenuW(menu, MF_STRING | (sel ? 0 : MF_GRAYED), IDM_CTX_COMPLETE, L"Completar / Reabrir");
  }
  AppendMenuW(menu, MF_STRING | (sel ? 0 : MF_GRAYED), IDM_CTX_DELETE, L"Eliminar\tSupr");
  AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(menu, MF_STRING, IDM_CTX_REFRESH, L"Actualizar\tF5");
  if (!g_showTasks) {
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, IDM_CTX_TODAY, L"Ir a hoy");
  }
  SetForegroundWindow(g_main);
  TrackPopupMenu(menu, TPM_RIGHTBUTTON, pt.x, pt.y, 0, g_main, nullptr);
  DestroyMenu(menu);
}

void ResizeListColumns() {
  if (!g_list) return;
  RECT rc{};
  GetClientRect(g_list, &rc);
  const int total = rc.right - rc.left;
  if (total < 80) return;
  if (g_showTasks) {
    const int due = 140, st = 120, pri = 90;
    int title = total - due - st - pri - 4;
    if (title < 120) title = 120;
    ListView_SetColumnWidth(g_list, 0, title);
    ListView_SetColumnWidth(g_list, 1, due);
    ListView_SetColumnWidth(g_list, 2, st);
    ListView_SetColumnWidth(g_list, 3, pri);
  } else {
    const int start = 130, end = 130, place = 120, avisos = 90;
    int title = total - start - end - place - avisos - 4;
    if (title < 100) title = 100;
    ListView_SetColumnWidth(g_list, 0, title);
    ListView_SetColumnWidth(g_list, 1, start);
    ListView_SetColumnWidth(g_list, 2, end);
    ListView_SetColumnWidth(g_list, 3, place);
    ListView_SetColumnWidth(g_list, 4, avisos);
  }
}

struct ConnectDlgData {
  CalendarAccount account;
  bool editing = false;
  std::vector<DiscoveredCalendar> discovered;
};

struct PickCalDlgData {
  std::vector<DiscoveredCalendar> calendars;
  std::vector<char> selected;
};

INT_PTR CALLBACK ConnectDlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
  ConnectDlgData* data = reinterpret_cast<ConnectDlgData*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  switch (msg) {
    case WM_INITDIALOG: {
      data = reinterpret_cast<ConnectDlgData*>(lParam);
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)data);
      SetDlgItemTextW(hwnd, IDC_CONNECT_NAME, data->account.displayName.c_str());
      SetDlgItemTextW(hwnd, IDC_URL,
                      data->account.serverUrl.empty() ? L"https://" : data->account.serverUrl.c_str());
      SetDlgItemTextW(hwnd, IDC_USER, data->account.username.c_str());
      SetDlgItemTextW(hwnd, IDC_PASS, data->account.password.c_str());
      CheckDlgButton(hwnd, IDC_REMEMBER_PASS,
                     data->account.rememberPassword ? BST_CHECKED : BST_UNCHECKED);
      ShowWindow(GetDlgItem(hwnd, IDC_DEMO), SW_HIDE);
      SetWindowTextW(hwnd, data->editing ? L"Editar calendario" : L"Añadir calendario");
      return TRUE;
    }
    case WM_COMMAND: {
      const int id = LOWORD(wParam);
      if (id == IDC_CONNECT_CANCEL || id == IDCANCEL) {
        EndDialog(hwnd, IDCANCEL);
        return TRUE;
      }
      if (id == IDC_CONNECT_OK || id == IDOK) {
        wchar_t buf[1024]{};
        GetDlgItemTextW(hwnd, IDC_CONNECT_NAME, buf, 1024);
        data->account.displayName = buf;
        GetDlgItemTextW(hwnd, IDC_URL, buf, 1024);
        data->account.serverUrl = buf;
        GetDlgItemTextW(hwnd, IDC_USER, buf, 1024);
        data->account.username = buf;
        GetDlgItemTextW(hwnd, IDC_PASS, buf, 1024);
        data->account.password = buf;
        SecureZeroMemory(buf, sizeof(buf));
        data->account.rememberPassword =
            IsDlgButtonChecked(hwnd, IDC_REMEMBER_PASS) == BST_CHECKED;

        if (data->account.serverUrl.empty() || data->account.username.empty()) {
          MessageBoxW(hwnd, L"Indique URL y usuario.", L"Conexión", MB_ICONINFORMATION);
          return TRUE;
        }
        {
          std::wstring urlLower = data->account.serverUrl;
          CharLowerBuffW(urlLower.data(), (DWORD)urlLower.size());
          if (urlLower.rfind(L"http://", 0) == 0) {
            const int ans = MessageBoxW(
                hwnd,
                L"La URL usa HTTP (sin cifrado). La contraseña viajaría en claro por la red.\n\n"
                L"¿Continuar de todos modos? Se recomienda HTTPS.",
                L"Conexión insegura", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
            if (ans != IDYES) return TRUE;
          }
        }
        if (data->account.password.empty()) {
          LoadStoredPassword(data->account.serverUrl, data->account.username, data->account.password);
        }
        if (data->account.password.empty()) {
          MessageBoxW(hwnd, L"Indique la contraseña (o active «Recordar contraseña» tras conectar).",
                      L"Conexión", MB_ICONINFORMATION);
          return TRUE;
        }

        ConnectionConfig cfg = ConfigForAccount(data->account);
        SetCursor(LoadCursor(nullptr, IDC_WAIT));
        auto discovered = g_client.DiscoverCalendars(cfg);
        SetCursor(LoadCursor(nullptr, IDC_ARROW));
        if (!discovered.ok) {
          MessageBoxW(hwnd, discovered.error.c_str(), L"Conexión fallida", MB_ICONERROR);
          return TRUE;
        }
        data->discovered = discovered.calendars;
        if (!discovered.warning.empty()) {
          MessageBoxW(hwnd, discovered.warning.c_str(), L"Conexión", MB_ICONINFORMATION);
        }
        EndDialog(hwnd, IDOK);
        return TRUE;
      }
      break;
    }
  }
  return FALSE;
}

INT_PTR CALLBACK PickCalDlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
  PickCalDlgData* data = reinterpret_cast<PickCalDlgData*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  switch (msg) {
    case WM_INITDIALOG: {
      data = reinterpret_cast<PickCalDlgData*>(lParam);
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)data);
      HWND list = GetDlgItem(hwnd, IDC_PICK_LIST);
      ListView_SetExtendedListViewStyle(list, LVS_EX_FULLROWSELECT | LVS_EX_CHECKBOXES);
      LVCOLUMNW col{};
      col.mask = LVCF_TEXT | LVCF_WIDTH;
      col.pszText = (LPWSTR)L"Calendario";
      col.cx = 140;
      ListView_InsertColumn(list, 0, &col);
      col.pszText = (LPWSTR)L"URL";
      col.cx = 160;
      ListView_InsertColumn(list, 1, &col);
      data->selected.assign(data->calendars.size(), 1);
      for (int i = 0; i < (int)data->calendars.size(); ++i) {
        LVITEMW item{};
        item.mask = LVIF_TEXT | LVIF_PARAM;
        item.iItem = i;
        item.pszText = const_cast<LPWSTR>(data->calendars[i].displayName.c_str());
        item.lParam = i;
        ListView_InsertItem(list, &item);
        ListView_SetItemText(list, i, 1, const_cast<LPWSTR>(data->calendars[i].url.c_str()));
        ListView_SetCheckState(list, i, TRUE);
      }
      return TRUE;
    }
    case WM_COMMAND: {
      const int id = LOWORD(wParam);
      if (id == IDC_PICK_CANCEL || id == IDCANCEL) {
        EndDialog(hwnd, IDCANCEL);
        return TRUE;
      }
      if (id == IDC_PICK_OK || id == IDOK) {
        HWND list = GetDlgItem(hwnd, IDC_PICK_LIST);
        bool any = false;
        for (int i = 0; i < (int)data->calendars.size(); ++i) {
          data->selected[i] = ListView_GetCheckState(list, i) ? 1 : 0;
          if (data->selected[i]) any = true;
        }
        if (!any) {
          MessageBoxW(hwnd, L"Marque al menos un calendario.", L"Elegir calendarios",
                      MB_ICONINFORMATION);
          return TRUE;
        }
        EndDialog(hwnd, IDOK);
        return TRUE;
      }
      break;
    }
  }
  return FALSE;
}

void RefreshCalendarsDlgList(HWND hwnd) {
  HWND list = GetDlgItem(hwnd, IDC_CAL_LIST);
  if (!list) return;
  ListView_DeleteAllItems(list);
  for (int i = 0; i < (int)g_calendars.size(); ++i) {
    const auto& cal = g_calendars[i];
    LVITEMW item{};
    item.mask = LVIF_TEXT | LVIF_PARAM;
    item.iItem = i;
    item.pszText = const_cast<LPWSTR>(cal.displayName.c_str());
    item.lParam = i;
    ListView_InsertItem(list, &item);
    ListView_SetItemText(list, i, 1, const_cast<LPWSTR>(cal.username.c_str()));
    ListView_SetItemText(list, i, 2, const_cast<LPWSTR>(cal.enabled ? L"Sí" : L"No"));
    ListView_SetItemText(list, i, 3, const_cast<LPWSTR>(i == g_defaultCalendar ? L"Sí" : L""));
  }
}

int SelectedCalendarDlgIndex(HWND hwnd) {
  HWND list = GetDlgItem(hwnd, IDC_CAL_LIST);
  return ListView_GetNextItem(list, -1, LVNI_SELECTED);
}

void SyncCalendarsDlgDemo(HWND hwnd) {
  const bool demo = IsDlgButtonChecked(hwnd, IDC_CAL_DEMO) == BST_CHECKED;
  EnableWindow(GetDlgItem(hwnd, IDC_CAL_LIST), !demo);
  EnableWindow(GetDlgItem(hwnd, IDC_CAL_ADD), !demo);
  EnableWindow(GetDlgItem(hwnd, IDC_CAL_EDIT), !demo);
  EnableWindow(GetDlgItem(hwnd, IDC_CAL_REMOVE), !demo);
  EnableWindow(GetDlgItem(hwnd, IDC_CAL_DEFAULT), !demo);
  EnableWindow(GetDlgItem(hwnd, IDC_CAL_TOGGLE), !demo);
}

bool AddDiscoveredCalendars(HWND owner, ConnectDlgData& data) {
  std::vector<DiscoveredCalendar> chosen = data.discovered;
  if (chosen.size() > 1) {
    PickCalDlgData pick;
    pick.calendars = chosen;
    if (DialogBoxParamW(g_inst, MAKEINTRESOURCEW(IDD_PICKCALS), owner, PickCalDlgProc,
                        (LPARAM)&pick) != IDOK) {
      return false;
    }
    chosen.clear();
    for (int i = 0; i < (int)pick.calendars.size(); ++i) {
      if (pick.selected[i]) chosen.push_back(pick.calendars[i]);
    }
  }
  int added = 0;
  for (const auto& found : chosen) {
    if (CalendarUrlAlreadyAdded(found.url)) continue;
    CalendarAccount cal = data.account;
    cal.calendarUrl = found.url;
    cal.id = MakeCalendarId(found.url);
    if (cal.displayName.empty() || chosen.size() > 1) cal.displayName = found.displayName;
    if (cal.displayName.empty()) cal.displayName = L"Calendario";
    cal.enabled = true;
    g_calendars.push_back(std::move(cal));
    ++added;
  }
  if (added == 0) {
    MessageBoxW(owner, L"Esos calendarios ya estaban configurados.", L"Calendarios",
                MB_ICONINFORMATION);
    return false;
  }
  if (g_defaultCalendar < 0 || g_defaultCalendar >= (int)g_calendars.size()) g_defaultCalendar = 0;
  return true;
}

INT_PTR CALLBACK CalendarsDlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM) {
  switch (msg) {
    case WM_INITDIALOG: {
      HWND list = GetDlgItem(hwnd, IDC_CAL_LIST);
      ListView_SetExtendedListViewStyle(list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
      LVCOLUMNW col{};
      col.mask = LVCF_TEXT | LVCF_WIDTH;
      col.pszText = (LPWSTR)L"Nombre";
      col.cx = 110;
      ListView_InsertColumn(list, 0, &col);
      col.pszText = (LPWSTR)L"Usuario";
      col.cx = 70;
      ListView_InsertColumn(list, 1, &col);
      col.pszText = (LPWSTR)L"Visible";
      col.cx = 55;
      ListView_InsertColumn(list, 2, &col);
      col.pszText = (LPWSTR)L"Predet.";
      col.cx = 55;
      ListView_InsertColumn(list, 3, &col);
      CheckDlgButton(hwnd, IDC_CAL_DEMO, g_cfg.demoMode ? BST_CHECKED : BST_UNCHECKED);
      RefreshCalendarsDlgList(hwnd);
      SyncCalendarsDlgDemo(hwnd);
      return TRUE;
    }
    case WM_COMMAND: {
      const int id = LOWORD(wParam);
      if (id == IDC_CAL_DEMO && HIWORD(wParam) == BN_CLICKED) {
        SyncCalendarsDlgDemo(hwnd);
        return TRUE;
      }
      if (id == IDC_CAL_ADD) {
        ConnectDlgData data;
        data.account.serverUrl = g_cfg.serverUrl.empty() ? L"https://" : g_cfg.serverUrl;
        data.account.username = g_cfg.username;
        data.account.password = g_cfg.password;
        data.account.rememberPassword = true;
        if (DialogBoxParamW(g_inst, MAKEINTRESOURCEW(IDD_CONNECT), hwnd, ConnectDlgProc,
                            (LPARAM)&data) == IDOK) {
          AddDiscoveredCalendars(hwnd, data);
          RefreshCalendarsDlgList(hwnd);
        }
        return TRUE;
      }
      if (id == IDC_CAL_EDIT) {
        const int idx = SelectedCalendarDlgIndex(hwnd);
        if (idx < 0 || idx >= (int)g_calendars.size()) {
          MessageBoxW(hwnd, L"Seleccione un calendario.", L"Calendarios", MB_ICONINFORMATION);
          return TRUE;
        }
        ConnectDlgData data;
        data.editing = true;
        data.account = g_calendars[idx];
        if (DialogBoxParamW(g_inst, MAKEINTRESOURCEW(IDD_CONNECT), hwnd, ConnectDlgProc,
                            (LPARAM)&data) == IDOK) {
          CalendarAccount updated = data.account;
          const DiscoveredCalendar* pick = nullptr;
          for (const auto& found : data.discovered) {
            if (found.url == g_calendars[idx].calendarUrl) {
              pick = &found;
              break;
            }
          }
          if (!pick && !data.discovered.empty()) pick = &data.discovered[0];
          if (pick) {
            updated.calendarUrl = pick->url;
            updated.id = MakeCalendarId(updated.calendarUrl);
            if (updated.displayName.empty()) updated.displayName = pick->displayName;
          }
          updated.enabled = g_calendars[idx].enabled;
          g_calendars[idx] = std::move(updated);
          RefreshCalendarsDlgList(hwnd);
        }
        return TRUE;
      }
      if (id == IDC_CAL_REMOVE) {
        const int idx = SelectedCalendarDlgIndex(hwnd);
        if (idx < 0 || idx >= (int)g_calendars.size()) {
          MessageBoxW(hwnd, L"Seleccione un calendario.", L"Calendarios", MB_ICONINFORMATION);
          return TRUE;
        }
        g_calendars.erase(g_calendars.begin() + idx);
        if (g_defaultCalendar >= (int)g_calendars.size()) g_defaultCalendar = 0;
        RefreshCalendarsDlgList(hwnd);
        return TRUE;
      }
      if (id == IDC_CAL_DEFAULT) {
        const int idx = SelectedCalendarDlgIndex(hwnd);
        if (idx < 0 || idx >= (int)g_calendars.size()) {
          MessageBoxW(hwnd, L"Seleccione un calendario.", L"Calendarios", MB_ICONINFORMATION);
          return TRUE;
        }
        g_defaultCalendar = idx;
        RefreshCalendarsDlgList(hwnd);
        return TRUE;
      }
      if (id == IDC_CAL_TOGGLE) {
        const int idx = SelectedCalendarDlgIndex(hwnd);
        if (idx < 0 || idx >= (int)g_calendars.size()) {
          MessageBoxW(hwnd, L"Seleccione un calendario.", L"Calendarios", MB_ICONINFORMATION);
          return TRUE;
        }
        g_calendars[idx].enabled = !g_calendars[idx].enabled;
        RefreshCalendarsDlgList(hwnd);
        return TRUE;
      }
      if (id == IDC_CAL_CLOSE || id == IDOK || id == IDCANCEL) {
        const bool demo = IsDlgButtonChecked(hwnd, IDC_CAL_DEMO) == BST_CHECKED;
        if (demo) {
          if (!g_cfg.demoMode) {
            g_liveCalendars = g_calendars;
            g_liveDefaultCalendar = g_defaultCalendar;
          }
          g_cfg.demoMode = true;
          EnsureDemoCalendars();
          g_demo = std::make_unique<DemoStore>();
        } else {
          if (g_cfg.demoMode) {
            g_calendars = g_liveCalendars;
            g_defaultCalendar = g_liveDefaultCalendar;
          } else {
            g_liveCalendars = g_calendars;
            g_liveDefaultCalendar = g_defaultCalendar;
          }
          g_cfg.demoMode = false;
          if (g_calendars.empty()) {
            MessageBoxW(hwnd, L"Añada al menos un calendario, o active el modo demo.", L"Calendarios",
                        MB_ICONINFORMATION);
            return TRUE;
          }
        }
        SyncCfgFromDefaultCalendar();
        SaveSettings();
        g_connected = demo || !g_calendars.empty();
        EndDialog(hwnd, IDOK);
        return TRUE;
      }
      break;
    }
  }
  return FALSE;
}

struct EventDlgData {
  CalendarEvent* ev = nullptr;
  bool isNew = true;
  std::vector<EventAlarm> alarms;  // working copy while dialog open
};

struct AlarmDlgData {
  EventAlarm* alarm = nullptr;
};

static void RefreshAlarmList(HWND hwnd, const std::vector<EventAlarm>& alarms) {
  HWND lb = GetDlgItem(hwnd, IDC_EV_ALARMS);
  if (!lb) return;
  SendMessageW(lb, LB_RESETCONTENT, 0, 0);
  for (const auto& a : alarms) {
    std::wstring label = FormatAlarmLabel(a);
    SendMessageW(lb, LB_ADDSTRING, 0, (LPARAM)label.c_str());
  }
}

INT_PTR CALLBACK AlarmDlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
  AlarmDlgData* data = reinterpret_cast<AlarmDlgData*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  switch (msg) {
    case WM_INITDIALOG: {
      data = reinterpret_cast<AlarmDlgData*>(lParam);
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)data);
      SetWindowTextW(hwnd, L"Notificación");

      HWND unit = GetDlgItem(hwnd, IDC_AL_UNIT);
      SendMessageW(unit, CB_ADDSTRING, 0, (LPARAM)L"minutos");
      SendMessageW(unit, CB_ADDSTRING, 0, (LPARAM)L"horas");
      SendMessageW(unit, CB_ADDSTRING, 0, (LPARAM)L"días");

      int m = data->alarm->minutesBefore < 0 ? 0 : data->alarm->minutesBefore;
      int amount = m;
      int unitIdx = 0;
      if (m > 0 && m % 1440 == 0) {
        amount = m / 1440;
        unitIdx = 2;
      } else if (m > 0 && m % 60 == 0) {
        amount = m / 60;
        unitIdx = 1;
      }
      SetDlgItemInt(hwnd, IDC_AL_AMOUNT, (UINT)amount, FALSE);
      SendMessageW(unit, CB_SETCURSEL, unitIdx, 0);
      SetDlgItemTextW(hwnd, IDC_AL_DESC, data->alarm->description.c_str());
      return TRUE;
    }
    case WM_COMMAND: {
      const int id = LOWORD(wParam);
      if (id == IDC_AL_CANCEL || id == IDCANCEL) {
        EndDialog(hwnd, IDCANCEL);
        return TRUE;
      }
      if (id == IDC_AL_OK || id == IDOK) {
        BOOL ok = FALSE;
        UINT amount = GetDlgItemInt(hwnd, IDC_AL_AMOUNT, &ok, FALSE);
        if (!ok) {
          MessageBoxW(hwnd, L"Indique un número válido.", L"Notificación", MB_ICONINFORMATION);
          return TRUE;
        }
        int unitIdx = (int)SendDlgItemMessageW(hwnd, IDC_AL_UNIT, CB_GETCURSEL, 0, 0);
        int minutes = (int)amount;
        if (unitIdx == 1)
          minutes *= 60;
        else if (unitIdx == 2)
          minutes *= 1440;
        data->alarm->minutesBefore = minutes;
        wchar_t buf[512]{};
        GetDlgItemTextW(hwnd, IDC_AL_DESC, buf, 512);
        data->alarm->description = buf;
        EndDialog(hwnd, IDOK);
        return TRUE;
      }
      break;
    }
  }
  return FALSE;
}

void SetEventDateTimePickers(HWND hwnd, int idDate, int idTime, const std::wstring& iso) {
  SYSTEMTIME st{};
  GetLocalTime(&st);
  bool hasTime = false;
  if (!iso.empty()) IsoToLocalSystemTime(iso, st, hasTime);
  DateTime_SetSystemtime(GetDlgItem(hwnd, idDate), GDT_VALID, &st);
  DateTime_SetSystemtime(GetDlgItem(hwnd, idTime), GDT_VALID, &st);
}

std::wstring ReadEventDateTimeIso(HWND hwnd, int idDate, int idTime, bool allDay) {
  SYSTEMTIME dateSt{}, timeSt{};
  if (DateTime_GetSystemtime(GetDlgItem(hwnd, idDate), &dateSt) != GDT_VALID) return {};
  if (!allDay) {
    if (DateTime_GetSystemtime(GetDlgItem(hwnd, idTime), &timeSt) != GDT_VALID) return {};
    dateSt.wHour = timeSt.wHour;
    dateSt.wMinute = timeSt.wMinute;
    dateSt.wSecond = 0;
    dateSt.wMilliseconds = 0;
  } else {
    dateSt.wHour = 0;
    dateSt.wMinute = 0;
    dateSt.wSecond = 0;
    dateSt.wMilliseconds = 0;
  }
  return LocalSystemTimeToIso(dateSt, allDay);
}

void UpdateEventTimePickersEnabled(HWND hwnd) {
  const bool allDay = IsDlgButtonChecked(hwnd, IDC_EV_ALLDAY) == BST_CHECKED;
  EnableWindow(GetDlgItem(hwnd, IDC_EV_START_TIME), !allDay);
  EnableWindow(GetDlgItem(hwnd, IDC_EV_END_TIME), !allDay);
}

void FillCalendarCombo(HWND hwnd, int comboId, const std::wstring& selectedId, bool enabled) {
  HWND combo = GetDlgItem(hwnd, comboId);
  if (!combo) return;
  SendMessageW(combo, CB_RESETCONTENT, 0, 0);
  int sel = 0;
  int added = 0;
  for (const auto& cal : g_calendars) {
    if (!cal.enabled && cal.id != selectedId) continue;
    const int idx = (int)SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)cal.displayName.c_str());
    SendMessageW(combo, CB_SETITEMDATA, idx, (LPARAM)added);
    if (cal.id == selectedId) sel = idx;
    ++added;
  }
  if (added == 0 && DefaultCalendarAccount()) {
    SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)DefaultCalendarAccount()->displayName.c_str());
  }
  SendMessageW(combo, CB_SETCURSEL, sel, 0);
  EnableWindow(combo, enabled);
}

bool ReadCalendarCombo(HWND hwnd, int comboId, std::wstring& idOut, std::wstring& nameOut) {
  HWND combo = GetDlgItem(hwnd, comboId);
  const int sel = combo ? (int)SendMessageW(combo, CB_GETCURSEL, 0, 0) : -1;
  int visible = 0;
  for (const auto& cal : g_calendars) {
    if (!cal.enabled) continue;
    if (visible == sel) {
      idOut = cal.id;
      nameOut = cal.displayName;
      return true;
    }
    ++visible;
  }
  if (CalendarAccount* cal = DefaultCalendarAccount()) {
    idOut = cal->id;
    nameOut = cal->displayName;
    return true;
  }
  return false;
}

INT_PTR CALLBACK EventDlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
  EventDlgData* data = reinterpret_cast<EventDlgData*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  switch (msg) {
    case WM_INITDIALOG: {
      data = reinterpret_cast<EventDlgData*>(lParam);
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)data);
      data->alarms = data->ev->alarms;
      SetWindowTextW(hwnd, data->isNew ? L"Nuevo evento" : L"Editar evento");
      SetDlgItemTextW(hwnd, IDC_EV_TITLE, data->ev->title.c_str());
      SetEventDateTimePickers(hwnd, IDC_EV_START_DATE, IDC_EV_START_TIME, data->ev->startIso);
      SetEventDateTimePickers(hwnd, IDC_EV_END_DATE, IDC_EV_END_TIME, data->ev->endIso);
      SetDlgItemTextW(hwnd, IDC_EV_LOCATION, data->ev->location.c_str());
      SetDlgItemTextW(hwnd, IDC_EV_DESC, data->ev->description.c_str());
      CheckDlgButton(hwnd, IDC_EV_ALLDAY, data->ev->allDay ? BST_CHECKED : BST_UNCHECKED);
      UpdateEventTimePickersEnabled(hwnd);
      SetDlgItemTextW(hwnd, IDC_EV_ALARM_ADD, L"Añadir");
      RefreshAlarmList(hwnd, data->alarms);
      if (data->ev->calendarId.empty()) {
        if (CalendarAccount* cal = DefaultCalendarAccount()) {
          data->ev->calendarId = cal->id;
          data->ev->calendarName = cal->displayName;
        }
      }
      FillCalendarCombo(hwnd, IDC_EV_CALENDAR, data->ev->calendarId, data->isNew);
      return TRUE;
    }
    case WM_COMMAND: {
      const int id = LOWORD(wParam);
      if (id == IDC_EV_CANCEL || id == IDCANCEL) {
        EndDialog(hwnd, IDCANCEL);
        return TRUE;
      }
      if (id == IDC_EV_ALLDAY && HIWORD(wParam) == BN_CLICKED) {
        UpdateEventTimePickersEnabled(hwnd);
        return TRUE;
      }
      if (id == IDC_EV_ALARM_ADD) {
        EventAlarm alarm;
        alarm.minutesBefore = 15;
        AlarmDlgData ad{&alarm};
        if (DialogBoxParamW(g_inst, MAKEINTRESOURCEW(IDD_ALARM), hwnd, AlarmDlgProc, (LPARAM)&ad) ==
            IDOK) {
          data->alarms.push_back(alarm);
          RefreshAlarmList(hwnd, data->alarms);
        }
        return TRUE;
      }
      if (id == IDC_EV_ALARM_EDIT ||
          (id == IDC_EV_ALARMS && HIWORD(wParam) == LBN_DBLCLK)) {
        int sel = (int)SendDlgItemMessageW(hwnd, IDC_EV_ALARMS, LB_GETCURSEL, 0, 0);
        if (sel < 0 || sel >= (int)data->alarms.size()) {
          if (id == IDC_EV_ALARM_EDIT)
            MessageBoxW(hwnd, L"Seleccione una notificación.", L"Notificaciones",
                        MB_ICONINFORMATION);
          return TRUE;
        }
        EventAlarm alarm = data->alarms[sel];
        AlarmDlgData ad{&alarm};
        if (DialogBoxParamW(g_inst, MAKEINTRESOURCEW(IDD_ALARM), hwnd, AlarmDlgProc, (LPARAM)&ad) ==
            IDOK) {
          data->alarms[sel] = alarm;
          RefreshAlarmList(hwnd, data->alarms);
          SendDlgItemMessageW(hwnd, IDC_EV_ALARMS, LB_SETCURSEL, sel, 0);
        }
        return TRUE;
      }
      if (id == IDC_EV_ALARM_DEL) {
        int sel = (int)SendDlgItemMessageW(hwnd, IDC_EV_ALARMS, LB_GETCURSEL, 0, 0);
        if (sel < 0 || sel >= (int)data->alarms.size()) {
          MessageBoxW(hwnd, L"Seleccione una notificación.", L"Notificaciones",
                      MB_ICONINFORMATION);
          return TRUE;
        }
        data->alarms.erase(data->alarms.begin() + sel);
        RefreshAlarmList(hwnd, data->alarms);
        return TRUE;
      }
      if (id == IDC_EV_OK || id == IDOK) {
        wchar_t buf[2048]{};
        GetDlgItemTextW(hwnd, IDC_EV_TITLE, buf, 2048);
        data->ev->title = buf;
        data->ev->allDay = IsDlgButtonChecked(hwnd, IDC_EV_ALLDAY) == BST_CHECKED;
        data->ev->startIso =
            ReadEventDateTimeIso(hwnd, IDC_EV_START_DATE, IDC_EV_START_TIME, data->ev->allDay);
        data->ev->endIso =
            ReadEventDateTimeIso(hwnd, IDC_EV_END_DATE, IDC_EV_END_TIME, data->ev->allDay);
        GetDlgItemTextW(hwnd, IDC_EV_LOCATION, buf, 2048);
        data->ev->location = buf;
        GetDlgItemTextW(hwnd, IDC_EV_DESC, buf, 2048);
        data->ev->description = buf;
        data->ev->alarms = data->alarms;
        if (data->isNew) {
          ReadCalendarCombo(hwnd, IDC_EV_CALENDAR, data->ev->calendarId, data->ev->calendarName);
        }
        if (data->ev->title.empty() || data->ev->startIso.empty() || data->ev->endIso.empty()) {
          MessageBoxW(hwnd, L"Título, inicio y fin son obligatorios.", L"Evento", MB_ICONINFORMATION);
          return TRUE;
        }
        // Compare as YYYYMMDDHHMM numerically via string compare works for ISO local form.
        if (data->ev->endIso < data->ev->startIso) {
          MessageBoxW(hwnd, L"La fecha/hora de fin debe ser posterior al inicio.", L"Evento",
                      MB_ICONINFORMATION);
          return TRUE;
        }
        EndDialog(hwnd, IDOK);
        return TRUE;
      }
      break;
    }
  }
  return FALSE;
}

void DoConnect() {
  if (DialogBoxParamW(g_inst, MAKEINTRESOURCEW(IDD_CALENDARS), g_main, CalendarsDlgProc, 0) == IDOK) {
    ResetLoadedEventRange();
    SetupListColumns();
    Layout(g_main);
    LoadEvents();
    ArmAutoRefreshTimer();
  }
}

struct TaskDlgData {
  CalendarTask* task = nullptr;
  bool isNew = true;
};

void UpdateTaskDueControls(HWND hwnd) {
  const bool noDue = IsDlgButtonChecked(hwnd, IDC_TASK_NODUE) == BST_CHECKED;
  const bool allDay = IsDlgButtonChecked(hwnd, IDC_TASK_ALLDAY) == BST_CHECKED;
  EnableWindow(GetDlgItem(hwnd, IDC_TASK_DUE_DATE), !noDue);
  EnableWindow(GetDlgItem(hwnd, IDC_TASK_DUE_TIME), !noDue && !allDay);
  EnableWindow(GetDlgItem(hwnd, IDC_TASK_ALLDAY), !noDue);
}

INT_PTR CALLBACK TaskDlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
  TaskDlgData* data = reinterpret_cast<TaskDlgData*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  switch (msg) {
    case WM_INITDIALOG: {
      data = reinterpret_cast<TaskDlgData*>(lParam);
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)data);
      SetWindowTextW(hwnd, data->isNew ? L"Nueva tarea" : L"Editar tarea");
      SetDlgItemTextW(hwnd, IDC_TASK_TITLE, data->task->title.c_str());
      SetDlgItemTextW(hwnd, IDC_TASK_DESC, data->task->description.c_str());

      HWND pri = GetDlgItem(hwnd, IDC_TASK_PRIORITY);
      SendMessageW(pri, CB_ADDSTRING, 0, (LPARAM)L"Sin prioridad");
      SendMessageW(pri, CB_ADDSTRING, 0, (LPARAM)L"Alta");
      SendMessageW(pri, CB_ADDSTRING, 0, (LPARAM)L"Media");
      SendMessageW(pri, CB_ADDSTRING, 0, (LPARAM)L"Baja");
      int priSel = 0;
      if (data->task->priority >= 1 && data->task->priority <= 3)
        priSel = 1;
      else if (data->task->priority >= 4 && data->task->priority <= 6)
        priSel = 2;
      else if (data->task->priority >= 7)
        priSel = 3;
      SendMessageW(pri, CB_SETCURSEL, priSel, 0);

      const bool noDue = data->task->dueIso.empty();
      CheckDlgButton(hwnd, IDC_TASK_NODUE, noDue ? BST_CHECKED : BST_UNCHECKED);
      CheckDlgButton(hwnd, IDC_TASK_ALLDAY, data->task->dueAllDay ? BST_CHECKED : BST_UNCHECKED);
      CheckDlgButton(hwnd, IDC_TASK_COMPLETED,
                     data->task->IsCompleted() ? BST_CHECKED : BST_UNCHECKED);
      SetEventDateTimePickers(hwnd, IDC_TASK_DUE_DATE, IDC_TASK_DUE_TIME,
                              noDue ? L"" : data->task->dueIso);
      UpdateTaskDueControls(hwnd);
      if (data->task->calendarId.empty()) {
        if (CalendarAccount* cal = DefaultCalendarAccount()) {
          data->task->calendarId = cal->id;
          data->task->calendarName = cal->displayName;
        }
      }
      FillCalendarCombo(hwnd, IDC_TASK_CALENDAR, data->task->calendarId, data->isNew);
      return TRUE;
    }
    case WM_COMMAND: {
      const int id = LOWORD(wParam);
      if (id == IDC_TASK_CANCEL || id == IDCANCEL) {
        EndDialog(hwnd, IDCANCEL);
        return TRUE;
      }
      if (id == IDC_TASK_NODUE || id == IDC_TASK_ALLDAY) {
        UpdateTaskDueControls(hwnd);
        return TRUE;
      }
      if (id == IDC_TASK_OK || id == IDOK) {
        wchar_t buf[2048]{};
        GetDlgItemTextW(hwnd, IDC_TASK_TITLE, buf, 2048);
        data->task->title = buf;
        GetDlgItemTextW(hwnd, IDC_TASK_DESC, buf, 2048);
        data->task->description = buf;
        const bool noDue = IsDlgButtonChecked(hwnd, IDC_TASK_NODUE) == BST_CHECKED;
        data->task->dueAllDay = IsDlgButtonChecked(hwnd, IDC_TASK_ALLDAY) == BST_CHECKED;
        if (noDue) {
          data->task->dueIso.clear();
        } else {
          data->task->dueIso = ReadEventDateTimeIso(hwnd, IDC_TASK_DUE_DATE, IDC_TASK_DUE_TIME,
                                                    data->task->dueAllDay);
        }
        int priSel = (int)SendDlgItemMessageW(hwnd, IDC_TASK_PRIORITY, CB_GETCURSEL, 0, 0);
        if (priSel == 1)
          data->task->priority = 1;
        else if (priSel == 2)
          data->task->priority = 5;
        else if (priSel == 3)
          data->task->priority = 9;
        else
          data->task->priority = 0;
        if (IsDlgButtonChecked(hwnd, IDC_TASK_COMPLETED) == BST_CHECKED) {
          data->task->status = L"COMPLETED";
          data->task->percentComplete = 100;
        } else {
          if (data->task->status == L"COMPLETED") data->task->status = L"NEEDS-ACTION";
          if (data->task->percentComplete >= 100) data->task->percentComplete = 0;
        }
        if (data->task->title.empty()) {
          MessageBoxW(hwnd, L"El título es obligatorio.", L"Tarea", MB_ICONINFORMATION);
          return TRUE;
        }
        if (data->isNew) {
          ReadCalendarCombo(hwnd, IDC_TASK_CALENDAR, data->task->calendarId, data->task->calendarName);
        }
        EndDialog(hwnd, IDOK);
        return TRUE;
      }
      break;
    }
  }
  return FALSE;
}

void SyncOptionsRefreshControls(HWND hwnd) {
  const bool on = IsDlgButtonChecked(hwnd, IDC_OPT_AUTO_REFRESH) == BST_CHECKED;
  EnableWindow(GetDlgItem(hwnd, IDC_OPT_REFRESH_MINUTES), on);
}

INT_PTR CALLBACK OptionsDlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM) {
  switch (msg) {
    case WM_INITDIALOG: {
      CheckDlgButton(hwnd, IDC_OPT_CLOSE_TO_TRAY,
                     g_cfg.closeToTray ? BST_CHECKED : BST_UNCHECKED);
      CheckDlgButton(hwnd, IDC_OPT_SYSTEM_NOTIFY,
                     g_cfg.systemNotifications ? BST_CHECKED : BST_UNCHECKED);
      const bool autoOn = g_cfg.autoRefreshMinutes > 0;
      CheckDlgButton(hwnd, IDC_OPT_AUTO_REFRESH, autoOn ? BST_CHECKED : BST_UNCHECKED);
      SetDlgItemInt(hwnd, IDC_OPT_REFRESH_MINUTES,
                    (UINT)(autoOn ? g_cfg.autoRefreshMinutes : 5), FALSE);
      SyncOptionsRefreshControls(hwnd);
      return TRUE;
    }
    case WM_COMMAND: {
      const int id = LOWORD(wParam);
      if (id == IDC_OPT_AUTO_REFRESH && HIWORD(wParam) == BN_CLICKED) {
        SyncOptionsRefreshControls(hwnd);
        return TRUE;
      }
      if (id == IDC_OPT_CANCEL || id == IDCANCEL) {
        EndDialog(hwnd, IDCANCEL);
        return TRUE;
      }
      if (id == IDC_OPT_OK || id == IDOK) {
        g_cfg.closeToTray = IsDlgButtonChecked(hwnd, IDC_OPT_CLOSE_TO_TRAY) == BST_CHECKED;
        g_cfg.systemNotifications =
            IsDlgButtonChecked(hwnd, IDC_OPT_SYSTEM_NOTIFY) == BST_CHECKED;
        if (IsDlgButtonChecked(hwnd, IDC_OPT_AUTO_REFRESH) == BST_CHECKED) {
          BOOL ok = FALSE;
          UINT mins = GetDlgItemInt(hwnd, IDC_OPT_REFRESH_MINUTES, &ok, FALSE);
          if (!ok || mins < 1 || mins > 120) {
            MessageBoxW(hwnd, L"Indique un intervalo entre 1 y 120 minutos.", L"Opciones",
                        MB_ICONINFORMATION);
            return TRUE;
          }
          g_cfg.autoRefreshMinutes = (int)mins;
        } else {
          g_cfg.autoRefreshMinutes = 0;
        }
        SaveSettings();
        ArmAutoRefreshTimer();
        SyncTrayForNotifications();
        if (!g_cfg.closeToTray && !g_cfg.systemNotifications && g_trayVisible &&
            IsWindowVisible(g_main)) {
          HideTrayIcon();
        }
        EndDialog(hwnd, IDOK);
        return TRUE;
      }
      break;
    }
  }
  return FALSE;
}

void DoOptions() {
  DialogBoxParamW(g_inst, MAKEINTRESOURCEW(IDD_OPTIONS), g_main, OptionsDlgProc, 0);
}

void DoNew() {
  if (!g_connected) {
    MessageBoxW(g_main, L"Conéctese primero (o use modo demo).", L"Cliente CalDAV", MB_ICONINFORMATION);
    return;
  }
  if (g_showTasks) {
    CalendarTask task;
    task.title = L"Nueva tarea";
    task.status = L"NEEDS-ACTION";
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t buf[40];
    swprintf(buf, 40, L"%04d-%02d-%02d", st.wYear, st.wMonth, st.wDay);
    task.dueIso = buf;
    task.dueAllDay = true;
    TaskDlgData data{&task, true};
    if (DialogBoxParamW(g_inst, MAKEINTRESOURCEW(IDD_TASK), g_main, TaskDlgProc, (LPARAM)&data) !=
        IDOK)
      return;
    try {
      if (g_cfg.demoMode)
        g_demo->CreateTask(task);
      else
        g_client.PutTask(ConfigForItem(task.calendarId), task);
      LoadTasks();
      SetStatus(L"Tarea creada.");
    } catch (const std::exception& ex) {
      MessageBoxA(g_main, ex.what(), "Error al crear tarea", MB_ICONERROR);
    }
    return;
  }

  CalendarEvent ev;
  ev.title = L"Nuevo evento";
  SYSTEMTIME st{};
  GetLocalTime(&st);
  // Prefill with the day selected in the month calendar.
  const int hour = (st.wHour + 1) % 24;
  st = g_selectedDay;
  wchar_t buf[40];
  swprintf(buf, 40, L"%04d-%02d-%02dT%02d:00", st.wYear, st.wMonth, st.wDay, hour);
  ev.startIso = buf;
  swprintf(buf, 40, L"%04d-%02d-%02dT%02d:00", st.wYear, st.wMonth, st.wDay, (hour + 1) % 24);
  ev.endIso = buf;
  ev.alarms.push_back(EventAlarm{15, L""});

  EventDlgData data{&ev, true};
  if (DialogBoxParamW(g_inst, MAKEINTRESOURCEW(IDD_EVENT), g_main, EventDlgProc, (LPARAM)&data) !=
      IDOK)
    return;

  try {
    if (g_cfg.demoMode) {
      g_demo->Create(ev);
    } else {
      g_client.PutEvent(ConfigForItem(ev.calendarId), ev);
    }
    ExpandLoadedRangeToEvent(ev);
    LoadEvents();
    SetStatus(L"Evento creado.");
  } catch (const std::exception& ex) {
    MessageBoxA(g_main, ex.what(), "Error al crear", MB_ICONERROR);
  }
}

void DoEdit() {
  int idx = SelectedIndex();
  if (idx < 0) {
    MessageBoxW(g_main, g_showTasks ? L"Seleccione una tarea." : L"Seleccione un evento.", L"Editar",
                MB_ICONINFORMATION);
    return;
  }
  if (g_showTasks) {
    CalendarTask task = g_tasks[idx];
    TaskDlgData data{&task, false};
    if (DialogBoxParamW(g_inst, MAKEINTRESOURCEW(IDD_TASK), g_main, TaskDlgProc, (LPARAM)&data) !=
        IDOK)
      return;
    try {
      if (g_cfg.demoMode)
        g_demo->UpdateTask(task);
      else
        g_client.UpdateTask(ConfigForItem(task.calendarId), task);
      LoadTasks();
      SetStatus(L"Tarea actualizada.");
    } catch (const std::exception& ex) {
      MessageBoxA(g_main, ex.what(), "Error al editar tarea", MB_ICONERROR);
    }
    return;
  }

  CalendarEvent ev = g_events[idx];
  EventDlgData data{&ev, false};
  if (DialogBoxParamW(g_inst, MAKEINTRESOURCEW(IDD_EVENT), g_main, EventDlgProc, (LPARAM)&data) !=
      IDOK)
    return;
  try {
    if (g_cfg.demoMode) {
      g_demo->Update(ev);
    } else {
      g_client.UpdateEvent(ConfigForItem(ev.calendarId), ev);
    }
    ExpandLoadedRangeToEvent(ev);
    LoadEvents();
    SetStatus(L"Evento actualizado.");
  } catch (const std::exception& ex) {
    MessageBoxA(g_main, ex.what(), "Error al editar", MB_ICONERROR);
  }
}

void DoDelete() {
  int idx = SelectedIndex();
  if (idx < 0) {
    MessageBoxW(g_main, g_showTasks ? L"Seleccione una tarea." : L"Seleccione un evento.",
                L"Eliminar", MB_ICONINFORMATION);
    return;
  }
  if (g_showTasks) {
    std::wstring q = L"¿Eliminar la tarea «" + g_tasks[idx].title + L"»?";
    if (MessageBoxW(g_main, q.c_str(), L"Eliminar tarea", MB_YESNO | MB_ICONWARNING) != IDYES)
      return;
    try {
      if (g_cfg.demoMode)
        g_demo->DeleteTask(g_tasks[idx].uid);
      else
        g_client.RemoveTask(ConfigForItem(g_tasks[idx].calendarId), g_tasks[idx]);
      LoadTasks();
      SetStatus(L"Tarea eliminada.");
    } catch (const std::exception& ex) {
      MessageBoxA(g_main, ex.what(), "Error al eliminar tarea", MB_ICONERROR);
    }
    return;
  }

  std::wstring q = L"¿Eliminar «" + g_events[idx].title + L"»?";
  if (MessageBoxW(g_main, q.c_str(), L"Eliminar evento", MB_YESNO | MB_ICONWARNING) != IDYES)
    return;
  try {
    if (g_cfg.demoMode) {
      g_demo->Delete(g_events[idx].uid);
    } else {
      g_client.RemoveEvent(ConfigForItem(g_events[idx].calendarId), g_events[idx]);
    }
    LoadEvents();
    SetStatus(L"Evento eliminado.");
  } catch (const std::exception& ex) {
    MessageBoxA(g_main, ex.what(), "Error al eliminar", MB_ICONERROR);
  }
}

void SetTaskCompleted(const std::wstring& uid, const std::wstring& calendarId, bool completed) {
  const int idx = FindTaskIndexByUid(uid, calendarId);
  if (idx < 0) return;
  CalendarTask task = g_tasks[idx];
  if (task.IsCompleted() == completed) return;
  if (completed) {
    task.status = L"COMPLETED";
    task.percentComplete = 100;
  } else {
    task.status = L"NEEDS-ACTION";
    task.percentComplete = 0;
  }
  try {
    if (g_cfg.demoMode)
      g_demo->UpdateTask(task);
    else
      g_client.UpdateTask(ConfigForItem(task.calendarId), task);
    LoadTasks();
    SetStatus(completed ? L"Tarea completada." : L"Tarea marcada como pendiente.");
  } catch (const std::exception& ex) {
    MessageBoxA(g_main, ex.what(), "Error al completar", MB_ICONERROR);
    RefreshList();  // restore checkbox state on failure
  }
}

void DoCompleteTask() {
  if (!g_showTasks) return;
  int idx = SelectedIndex();
  if (idx < 0) {
    MessageBoxW(g_main, L"Seleccione una tarea.", L"Completar", MB_ICONINFORMATION);
    return;
  }
  SetTaskCompleted(g_tasks[idx].uid, g_tasks[idx].calendarId, !g_tasks[idx].IsCompleted());
}

void Layout(HWND hwnd) {
  RECT rc{};
  GetClientRect(hwnd, &rc);
  const int pad = 10;
  const int gap = 6;
  const int btnH = 28;
  const int statusH = 24;
  const int headerH = 20;
  const int searchH = 24;
  const int calBtnH = 26;

  auto placeRow = [&](int y, std::initializer_list<std::pair<HWND, int>> items) {
    int x = pad;
    for (const auto& it : items) {
      if (!it.first) continue;
      if (it.second <= 0) {
        ShowWindow(it.first, SW_HIDE);
        continue;
      }
      MoveWindow(it.first, x, y, it.second, btnH, TRUE);
      x += it.second + gap;
    }
  };

  placeRow(pad, {
                    {GetDlgItem(hwnd, IDC_BTN_EVENTS), 92},
                    {GetDlgItem(hwnd, IDC_BTN_TASKS), 92},
                    {GetDlgItem(hwnd, IDC_BTN_CONNECT), 100},
                    {GetDlgItem(hwnd, IDC_BTN_REFRESH), 100},
                    {GetDlgItem(hwnd, IDC_BTN_OPTIONS), 100},
                });

  const int ySep = pad + btnH + 4;
  if (HWND sep = GetDlgItem(hwnd, IDC_TOOL_SEP)) {
    MoveWindow(sep, pad, ySep, rc.right - 2 * pad, 2, TRUE);
    ShowWindow(sep, SW_SHOW);
  }

  const int y2 = ySep + 8;
  if (g_showTasks) {
    placeRow(y2, {
                     {GetDlgItem(hwnd, IDC_BTN_NEW), 110},
                     {GetDlgItem(hwnd, IDC_BTN_EDIT), 90},
                     {GetDlgItem(hwnd, IDC_BTN_COMPLETE), 100},
                     {GetDlgItem(hwnd, IDC_BTN_DELETE), 90},
                     {GetDlgItem(hwnd, IDC_BTN_PAST), 120},
                 });
  } else {
    HWND complete = GetDlgItem(hwnd, IDC_BTN_COMPLETE);
    if (complete) ShowWindow(complete, SW_HIDE);
    placeRow(y2, {
                     {GetDlgItem(hwnd, IDC_BTN_NEW), 110},
                     {GetDlgItem(hwnd, IDC_BTN_EDIT), 90},
                     {GetDlgItem(hwnd, IDC_BTN_DELETE), 90},
                     {GetDlgItem(hwnd, IDC_BTN_PAST), 120},
                 });
  }

  const int yContent = y2 + btnH + pad;
  const int contentH = rc.bottom - yContent - statusH - pad;
  const int legendH = ShowCalendarColors() ? 20 : 0;
  const int metaH = headerH + gap + searchH + (legendH ? gap + legendH : 0);
  // Calendar grid and event list share the same top edge.
  const int paneTop = yContent + metaH + 4;
  const int paneH = contentH - metaH - 4;

  auto placeEmptyOverList = [&](int left, int top, int width, int height) {
    if (!g_emptyHint) return;
    const int hintH = 64;
    const int hy = top + (height > hintH ? (height - hintH) / 3 : 8);
    MoveWindow(g_emptyHint, left + 12, hy, (width > 24 ? width - 24 : width), hintH, TRUE);
  };

  if (g_showTasks) {
    if (g_monthcal) ShowWindow(g_monthcal, SW_HIDE);
    for (int id : {IDC_BTN_TODAY, IDC_BTN_CLEAR_DAY, IDC_BTN_PREV_DAY, IDC_BTN_NEXT_DAY, IDC_CAL_HEADER,
                   IDC_CAL_SUBTITLE}) {
      if (HWND h = GetDlgItem(hwnd, id)) ShowWindow(h, SW_HIDE);
    }
    if (g_listHeader) {
      ShowWindow(g_listHeader, SW_SHOW);
      MoveWindow(g_listHeader, pad, yContent, rc.right - 2 * pad, headerH, TRUE);
    }
    HWND searchLabel = GetDlgItem(hwnd, IDC_SEARCH_LABEL);
    const int searchY = yContent + headerH + 2;
    const int labelW = 58;
    if (searchLabel) {
      ShowWindow(searchLabel, SW_SHOW);
      MoveWindow(searchLabel, pad, searchY + 2, labelW, searchH - 2, TRUE);
    }
    if (g_searchEdit) {
      ShowWindow(g_searchEdit, SW_SHOW);
      MoveWindow(g_searchEdit, pad + labelW + 4, searchY, rc.right - 2 * pad - labelW - 4, searchH,
                 TRUE);
    }
    if (g_calLegend) {
      if (legendH) {
        ShowWindow(g_calLegend, SW_SHOW);
        MoveWindow(g_calLegend, pad, searchY + searchH + 2, rc.right - 2 * pad, legendH, TRUE);
      } else {
        ShowWindow(g_calLegend, SW_HIDE);
      }
    }
    if (g_list) MoveWindow(g_list, pad, paneTop, rc.right - 2 * pad, paneH > 40 ? paneH : 40, TRUE);
    placeEmptyOverList(pad, paneTop, rc.right - 2 * pad, paneH);
  } else {
    int usedCalW = 280;
    RECT ideal{};
    if (g_monthcal) MonthCal_GetMinReqRect(g_monthcal, &ideal);
    int calW = ideal.right - ideal.left;
    int calH = ideal.bottom - ideal.top;
    if (calW < 1) calW = 280;
    if (calH < 1) calH = 220;
    usedCalW = calW;

    const int listLeft = pad + usedCalW + gap + 8;
    const int listW = rc.right - listLeft - pad;

    // Matching meta rows: titles on one line, subtitle/search on the next.
    if (HWND calHdr = GetDlgItem(hwnd, IDC_CAL_HEADER)) {
      ShowWindow(calHdr, SW_SHOW);
      MoveWindow(calHdr, pad, yContent, usedCalW, headerH, TRUE);
    }
    if (g_listHeader) {
      ShowWindow(g_listHeader, SW_SHOW);
      MoveWindow(g_listHeader, listLeft, yContent, listW > 40 ? listW : 40, headerH, TRUE);
    }
    const int subY = yContent + headerH + 2;
    if (HWND calSub = GetDlgItem(hwnd, IDC_CAL_SUBTITLE)) {
      ShowWindow(calSub, SW_SHOW);
      MoveWindow(calSub, pad, subY + 2, usedCalW, searchH - 2, TRUE);
    }
    HWND searchLabel = GetDlgItem(hwnd, IDC_SEARCH_LABEL);
    const int labelW = 58;
    if (searchLabel) {
      ShowWindow(searchLabel, SW_SHOW);
      MoveWindow(searchLabel, listLeft, subY + 2, labelW, searchH - 2, TRUE);
    }
    if (g_searchEdit) {
      ShowWindow(g_searchEdit, SW_SHOW);
      MoveWindow(g_searchEdit, listLeft + labelW + 4, subY,
                 (listW > labelW + 4 ? listW - labelW - 4 : 40), searchH, TRUE);
    }
    if (g_calLegend) {
      if (legendH) {
        ShowWindow(g_calLegend, SW_SHOW);
        MoveWindow(g_calLegend, listLeft, subY + searchH + 2, listW > 40 ? listW : 40, legendH, TRUE);
      } else {
        ShowWindow(g_calLegend, SW_HIDE);
      }
    }

    // Calendar and list top-aligned.
    const int calBtns = calBtnH + gap;
    int h = calH;
    if (h + calBtns > paneH && paneH > calBtns + 80) h = paneH - calBtns;
    if (g_monthcal) {
      ShowWindow(g_monthcal, SW_SHOW);
      MoveWindow(g_monthcal, pad, paneTop, calW, h, TRUE);
    }

    HWND prev = GetDlgItem(hwnd, IDC_BTN_PREV_DAY);
    HWND today = GetDlgItem(hwnd, IDC_BTN_TODAY);
    HWND next = GetDlgItem(hwnd, IDC_BTN_NEXT_DAY);
    if (HWND clearDay = GetDlgItem(hwnd, IDC_BTN_CLEAR_DAY)) ShowWindow(clearDay, SW_HIDE);
    int by = paneTop + h + gap;
    int bx = pad;
    const int navW = (calW - 2 * gap) / 3;
    if (prev) {
      ShowWindow(prev, SW_SHOW);
      MoveWindow(prev, bx, by, navW, calBtnH, TRUE);
      bx += navW + gap;
    }
    if (today) {
      ShowWindow(today, SW_SHOW);
      MoveWindow(today, bx, by, navW, calBtnH, TRUE);
      bx += navW + gap;
    }
    if (next) {
      ShowWindow(next, SW_SHOW);
      MoveWindow(next, bx, by, calW - (bx - pad), calBtnH, TRUE);
    }

    if (g_list)
      MoveWindow(g_list, listLeft, paneTop, listW > 40 ? listW : 40, paneH > 40 ? paneH : 40, TRUE);
    placeEmptyOverList(listLeft, paneTop, listW, paneH);
    UpdateMonthCalDayState();
    EnsureVisibleMonthsLoaded();
  }

  ResizeListColumns();
  if (g_status)
    MoveWindow(g_status, pad, rc.bottom - statusH - 2, rc.right - 2 * pad, statusH, TRUE);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
  switch (msg) {
    case WM_CREATE: {
      // View toggle (push-like checkboxes act as segmented control).
      CreateWindowW(L"BUTTON", L"Eventos",
                    WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX | BS_PUSHLIKE | WS_TABSTOP, 0, 0, 0, 0,
                    hwnd, (HMENU)(INT_PTR)IDC_BTN_EVENTS, g_inst, nullptr);
      CreateWindowW(L"BUTTON", L"Tareas",
                    WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX | BS_PUSHLIKE | WS_TABSTOP, 0, 0, 0, 0,
                    hwnd, (HMENU)(INT_PTR)IDC_BTN_TASKS, g_inst, nullptr);
      CreateWindowW(L"BUTTON", L"Conectar…", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_TABSTOP, 0,
                    0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_BTN_CONNECT, g_inst, nullptr);
      CreateWindowW(L"BUTTON", L"Actualizar", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_TABSTOP, 0,
                    0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_BTN_REFRESH, g_inst, nullptr);
      CreateWindowW(L"BUTTON", L"Nuevo evento", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_TABSTOP,
                    0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_BTN_NEW, g_inst, nullptr);
      CreateWindowW(L"BUTTON", L"Editar", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_TABSTOP, 0, 0,
                    0, 0, hwnd, (HMENU)(INT_PTR)IDC_BTN_EDIT, g_inst, nullptr);
      CreateWindowW(L"BUTTON", L"Completar", WS_CHILD | BS_PUSHBUTTON | WS_TABSTOP, 0, 0, 0, 0,
                    hwnd, (HMENU)(INT_PTR)IDC_BTN_COMPLETE, g_inst, nullptr);
      CreateWindowW(L"BUTTON", L"Eliminar", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_TABSTOP, 0, 0,
                    0, 0, hwnd, (HMENU)(INT_PTR)IDC_BTN_DELETE, g_inst, nullptr);
      CreateWindowW(L"BUTTON", L"Ver pasados", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_TABSTOP, 0,
                    0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_BTN_PAST, g_inst, nullptr);
      CreateWindowW(L"BUTTON", L"Ver todos", WS_CHILD | BS_PUSHBUTTON | WS_TABSTOP, 0, 0, 0, 0,
                    hwnd, (HMENU)(INT_PTR)IDC_BTN_CLEAR_DAY, g_inst, nullptr);
      CreateWindowW(L"BUTTON", L"Hoy", WS_CHILD | BS_PUSHBUTTON | WS_TABSTOP, 0, 0, 0, 0, hwnd,
                    (HMENU)(INT_PTR)IDC_BTN_TODAY, g_inst, nullptr);
      CreateWindowW(L"BUTTON", L"◀", WS_CHILD | BS_PUSHBUTTON | WS_TABSTOP, 0, 0, 0, 0, hwnd,
                    (HMENU)(INT_PTR)IDC_BTN_PREV_DAY, g_inst, nullptr);
      CreateWindowW(L"BUTTON", L"▶", WS_CHILD | BS_PUSHBUTTON | WS_TABSTOP, 0, 0, 0, 0, hwnd,
                    (HMENU)(INT_PTR)IDC_BTN_NEXT_DAY, g_inst, nullptr);
      CreateWindowW(L"BUTTON", L"Opciones…", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_TABSTOP, 0,
                    0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_BTN_OPTIONS, g_inst, nullptr);
      CreateWindowW(L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_ETCHEDHORZ, 0, 0, 0, 0, hwnd,
                    (HMENU)(INT_PTR)IDC_TOOL_SEP, g_inst, nullptr);

      // MCS_NOTODAY hides the "Hoy · fecha" footer; MCS_NOTODAYCIRCLE removes today's circle.
      g_monthcal = CreateWindowExW(0, MONTHCAL_CLASSW, L"",
                                   WS_CHILD | WS_VISIBLE | WS_BORDER | MCS_DAYSTATE | MCS_NOTODAY |
                                       MCS_NOTODAYCIRCLE,
                                   0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_MONTHCAL, g_inst, nullptr);
      GetLocalTime(&g_selectedDay);
      g_selectedDay.wHour = g_selectedDay.wMinute = g_selectedDay.wSecond =
          g_selectedDay.wMilliseconds = 0;
      if (g_monthcal) MonthCal_SetCurSel(g_monthcal, &g_selectedDay);

      CreateWindowW(L"STATIC", L"Calendario", WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX, 0, 0, 0,
                    0, hwnd, (HMENU)(INT_PTR)IDC_CAL_HEADER, g_inst, nullptr);
      CreateWindowW(L"STATIC", L"Seleccionado: Hoy", WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX, 0,
                    0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_CAL_SUBTITLE, g_inst, nullptr);

      g_listHeader = CreateWindowW(
          L"STATIC", L"Próximos eventos",
          WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX | SS_ENDELLIPSIS, 0, 0, 0, 0, hwnd,
          (HMENU)(INT_PTR)IDC_LIST_HEADER, g_inst, nullptr);
      g_calLegend = CreateWindowW(L"STATIC", L"", WS_CHILD | SS_OWNERDRAW | SS_NOPREFIX, 0, 0, 0, 0,
                                  hwnd, (HMENU)(INT_PTR)IDC_CAL_LEGEND, g_inst, nullptr);
      CreateWindowW(L"STATIC", L"Buscar:", WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX, 0, 0, 0, 0,
                    hwnd, (HMENU)(INT_PTR)IDC_SEARCH_LABEL, g_inst, nullptr);
      g_searchEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                     WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | WS_TABSTOP, 0, 0, 0, 0,
                                     hwnd, (HMENU)(INT_PTR)IDC_SEARCH, g_inst, nullptr);
      SendMessageW(g_searchEdit, EM_SETCUEBANNER, TRUE, (LPARAM)L"Título, lugar…");

      g_list = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
                               WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SINGLESEL |
                                   LVS_SHOWSELALWAYS | WS_TABSTOP,
                               0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_LIST, g_inst, nullptr);
      UpdateListExStyles();
      SetupListColumns();

      g_emptyHint = CreateWindowW(L"STATIC", L"", WS_CHILD | SS_CENTER | SS_NOPREFIX, 0, 0, 0, 0,
                                  hwnd, (HMENU)(INT_PTR)IDC_EMPTY_HINT, g_inst, nullptr);

      g_status = CreateWindowExW(WS_EX_STATICEDGE, L"STATIC",
                                 L"No conectado. Pulse Conectar… o use modo demo.",
                                 WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX | SS_CENTERIMAGE, 0,
                                 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_STATUS, g_inst, nullptr);

      g_tooltips = CreateWindowExW(0, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP,
                                   0, 0, 0, 0, hwnd, nullptr, g_inst, nullptr);
      if (g_tooltips) {
        SetWindowPos(g_tooltips, HWND_TOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        SendMessageW(g_tooltips, TTM_SETMAXTIPWIDTH, 0, 280);
        AddButtonTooltip(GetDlgItem(hwnd, IDC_BTN_EVENTS), L"Vista de eventos (Ctrl+1)");
        AddButtonTooltip(GetDlgItem(hwnd, IDC_BTN_TASKS), L"Vista de tareas (Ctrl+2)");
        AddButtonTooltip(GetDlgItem(hwnd, IDC_BTN_REFRESH), L"Actualizar (F5)");
        AddButtonTooltip(GetDlgItem(hwnd, IDC_BTN_NEW), L"Crear (Ctrl+N)");
        AddButtonTooltip(GetDlgItem(hwnd, IDC_BTN_EDIT), L"Editar selección (Entrar)");
        AddButtonTooltip(GetDlgItem(hwnd, IDC_BTN_DELETE), L"Eliminar selección (Supr)");
        AddButtonTooltip(GetDlgItem(hwnd, IDC_BTN_TODAY),
                         L"Ir a hoy (fecha de nuevos eventos)");
        AddButtonTooltip(GetDlgItem(hwnd, IDC_BTN_PREV_DAY), L"Día anterior");
        AddButtonTooltip(GetDlgItem(hwnd, IDC_BTN_NEXT_DAY), L"Día siguiente");
        AddButtonTooltip(GetDlgItem(hwnd, IDC_BTN_PAST),
                         L"Mostrar u ocultar elementos pasados o completados");
        AddButtonTooltip(g_searchEdit, L"Filtrar la lista por texto (Esc limpia)");
      }

      NONCLIENTMETRICSW ncm{sizeof(ncm)};
      SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0);
      g_uiFont = CreateFontIndirectW(&ncm.lfMessageFont);
      LOGFONTW lfBold = ncm.lfMessageFont;
      lfBold.lfWeight = FW_SEMIBOLD;
      g_uiFontBold = CreateFontIndirectW(&lfBold);
      // Content pane (calendar + list) shares one size so they stay visually coherent.
      // MonthCal needs themes off to honor WM_SETFONT; ~12 pt keeps it readable without
      // dwarfing the rest of the UI.
      {
        HDC screen = GetDC(nullptr);
        const int dpi = screen ? GetDeviceCaps(screen, LOGPIXELSY) : 96;
        if (screen) ReleaseDC(nullptr, screen);
        const int px = -MulDiv(12, dpi, 72);
        g_contentFont =
            CreateFontW(px, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                        DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        g_contentFontBold =
            CreateFontW(px, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                        DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
      }
      EnumChildWindows(
          hwnd,
          [](HWND child, LPARAM lp) -> BOOL {
            SendMessageW(child, WM_SETFONT, (WPARAM)lp, TRUE);
            return TRUE;
          },
          (LPARAM)g_uiFont);
      auto setContentFont = [](HWND h, HFONT font) {
        if (h && font) SendMessageW(h, WM_SETFONT, (WPARAM)font, TRUE);
      };
      setContentFont(g_list, g_contentFont);
      setContentFont(g_searchEdit, g_contentFont);
      setContentFont(GetDlgItem(hwnd, IDC_SEARCH_LABEL), g_contentFont);
      setContentFont(g_emptyHint, g_contentFont);
      setContentFont(GetDlgItem(hwnd, IDC_CAL_SUBTITLE), g_contentFont);
      setContentFont(g_listHeader, g_contentFontBold);
      setContentFont(g_calLegend, g_contentFont);
      setContentFont(GetDlgItem(hwnd, IDC_CAL_HEADER), g_contentFontBold);
      if (g_monthcal && g_contentFont) {
        SetWindowTheme(g_monthcal, L"", L"");
        SendMessageW(g_monthcal, WM_SETFONT, (WPARAM)g_contentFont, TRUE);
        InvalidateRect(g_monthcal, nullptr, TRUE);
      }

      CheckDlgButton(hwnd, IDC_BTN_EVENTS, BST_CHECKED);
      UpdateModeButtons();
      UpdateEmptyHint(0);
      Layout(hwnd);
      SetTimer(hwnd, IDT_ALARM_CHECK, kAlarmCheckMs, nullptr);
      ArmAutoRefreshTimer();
      return 0;
    }
    case WM_TASK_CHECK: {
      const std::wstring uid = g_pendingCheckUid;
      const std::wstring calendarId = g_pendingCheckCalendarId;
      const bool completed = g_pendingCheckCompleted;
      g_pendingCheckUid.clear();
      g_pendingCheckCalendarId.clear();
      SetTaskCompleted(uid, calendarId, completed);
      g_taskCheckBusy = false;
      return 0;
    }
    case WM_TIMER:
      if (wParam == IDT_ALARM_CHECK) {
        CheckDueAlarms();
        return 0;
      }
      if (wParam == IDT_AUTO_REFRESH) {
        OnAutoRefreshTick();
        return 0;
      }
      break;
    case WM_GETMINMAXINFO: {
      auto* mmi = reinterpret_cast<LPMINMAXINFO>(lParam);
      mmi->ptMinTrackSize.x = 760;
      mmi->ptMinTrackSize.y = 480;
      return 0;
    }
    case WM_SIZE:
      Layout(hwnd);
      return 0;
    case WM_COMMAND: {
      switch (LOWORD(wParam)) {
        case IDC_BTN_EVENTS:
          SwitchView(false);
          Layout(hwnd);
          break;
        case IDC_BTN_TASKS:
          SwitchView(true);
          Layout(hwnd);
          break;
        case IDC_BTN_CONNECT:
          DoConnect();
          break;
        case IDC_BTN_REFRESH:
        case IDM_CTX_REFRESH:
          if (g_connected) {
            if (g_showTasks)
              LoadTasks();
            else
              LoadEvents();
          } else {
            DoConnect();
          }
          break;
        case IDC_BTN_NEW:
        case IDM_CTX_NEW:
          DoNew();
          break;
        case IDC_BTN_EDIT:
        case IDM_CTX_EDIT:
          DoEdit();
          break;
        case IDC_BTN_COMPLETE:
        case IDM_CTX_COMPLETE:
          DoCompleteTask();
          break;
        case IDC_BTN_DELETE:
        case IDM_CTX_DELETE:
          DoDelete();
          break;
        case IDC_BTN_PAST:
          TogglePastEvents();
          break;
        case IDC_BTN_CLEAR_DAY:
          ClearSearchFilter();
          break;
        case IDC_BTN_TODAY:
        case IDM_CTX_TODAY:
          GoToToday();
          break;
        case IDC_BTN_PREV_DAY:
          ShiftSelectedDay(-1);
          break;
        case IDC_BTN_NEXT_DAY:
          ShiftSelectedDay(1);
          break;
        case IDC_BTN_OPTIONS:
          DoOptions();
          break;
        case IDC_SEARCH:
          if (HIWORD(wParam) == EN_CHANGE) {
            RefreshList();
          }
          break;
        case IDM_TRAY_RESTORE:
          RestoreFromTray();
          break;
        case IDM_TRAY_EXIT:
          RequestExit();
          break;
      }
      return 0;
    }
    case WM_NOTIFY: {
      auto* nm = reinterpret_cast<LPNMHDR>(lParam);
      if (nm->idFrom == IDC_LIST) {
        if (nm->code == NM_DBLCLK) {
          DoEdit();
          return 0;
        }
        if (nm->code == NM_RCLICK) {
          ShowListContextMenu();
          return 0;
        }
        if (nm->code == LVN_KEYDOWN) {
          auto* kd = reinterpret_cast<LPNMLVKEYDOWN>(lParam);
          if (kd->wVKey == VK_RETURN) {
            DoEdit();
            return 0;
          }
          if (kd->wVKey == VK_DELETE) {
            DoDelete();
            return 0;
          }
          if (kd->wVKey == VK_LEFT && !g_showTasks) {
            ShiftSelectedDay(-1);
            return 0;
          }
          if (kd->wVKey == VK_RIGHT && !g_showTasks) {
            ShiftSelectedDay(1);
            return 0;
          }
        }
        if (nm->code == LVN_COLUMNCLICK) {
          auto* lv = reinterpret_cast<LPNMLISTVIEW>(lParam);
          if (g_showTasks) OnTaskColumnClick(lv->iSubItem);
          return 0;
        }
        if (nm->code == LVN_GETINFOTIP) {
          auto* tip = reinterpret_cast<LPNMLVGETINFOTIPW>(lParam);
          LVITEMW item{};
          item.mask = LVIF_PARAM;
          item.iItem = tip->iItem;
          if (ListView_GetItem(g_list, &item)) {
            const int idx = (int)item.lParam;
            std::wstring name;
            if (g_showTasks && idx >= 0 && idx < (int)g_tasks.size())
              name = g_tasks[idx].calendarName;
            else if (!g_showTasks && idx >= 0 && idx < (int)g_events.size())
              name = g_events[idx].calendarName;
            if (!name.empty()) {
              std::wstring text = L"Calendario: " + name;
              lstrcpynW(tip->pszText, text.c_str(), tip->cchTextMax);
            }
          }
          return 0;
        }
        if (nm->code == LVN_ITEMCHANGED) {
          auto* lv = reinterpret_cast<LPNMLISTVIEW>(lParam);
          if (lv->uChanged & LVIF_STATE) {
            UpdateActionButtons();
            if (g_showTasks && !g_ignoreCheckNotify && !g_taskCheckBusy) {
              const UINT oldCheck = (lv->uOldState & LVIS_STATEIMAGEMASK);
              const UINT newCheck = (lv->uNewState & LVIS_STATEIMAGEMASK);
              // Ignore state-image setup (oldCheck == 0). A real click always
              // changes from unchecked (1) to checked (2) or the reverse.
              const bool oldIsCheck = (oldCheck == kCheckStateUnchecked ||
                                       oldCheck == kCheckStateChecked);
              const bool newIsCheck = (newCheck == kCheckStateUnchecked ||
                                       newCheck == kCheckStateChecked);
              if (oldIsCheck && newIsCheck && oldCheck != newCheck) {
                const int idx = (int)lv->lParam;
                if (idx >= 0 && idx < (int)g_tasks.size()) {
                  QueueTaskCheck(g_tasks[idx].uid, g_tasks[idx].calendarId,
                                 newCheck == kCheckStateChecked);
                }
              }
            }
          }
          return 0;
        }
        if (nm->code == NM_CUSTOMDRAW) {
          auto* cd = reinterpret_cast<LPNMLVCUSTOMDRAW>(lParam);
          if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
          if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) {
            const int idx = (int)cd->nmcd.lItemlParam;
            if (g_showTasks && idx >= 0 && idx < (int)g_tasks.size()) {
              if (ShowCalendarColors())
                cd->clrTextBk = CalendarRowColor(CalendarColorIndex(g_tasks[idx].calendarId));
              if (g_tasks[idx].IsCompleted()) {
                cd->clrText = RGB(120, 120, 120);
              } else if (IsTaskOverdue(g_tasks[idx])) {
                cd->clrText = RGB(176, 32, 32);
              } else if (g_tasks[idx].priority > 0 && g_tasks[idx].priority <= 3) {
                cd->clrText = RGB(140, 70, 0);
              }
            } else if (!g_showTasks && idx >= 0 && idx < (int)g_events.size()) {
              if (ShowCalendarColors())
                cd->clrTextBk = CalendarRowColor(CalendarColorIndex(g_events[idx].calendarId));
              if (IsEventBeforeToday(g_events[idx])) cd->clrText = RGB(120, 120, 120);
            }
            return CDRF_DODEFAULT;
          }
        }
      }
      if (nm->idFrom == IDC_MONTHCAL) {
        if (nm->code == MCN_SELECT || nm->code == MCN_SELCHANGE) {
          OnCalendarDaySelected();
          return 0;
        }
        if (nm->code == MCN_VIEWCHANGE) {
          EnsureVisibleMonthsLoaded();
          return 0;
        }
        if (nm->code == MCN_GETDAYSTATE) {
          FillDayState(reinterpret_cast<NMDAYSTATE*>(lParam));
          return 0;
        }
      }
      break;
    }
    case WM_TRAYICON: {
      // With NOTIFYICON_VERSION_4, the event is in LOWORD(lParam) and cursor
      // position is in wParam. Legacy mode still puts the message in lParam;
      // LOWORD covers both when HIWORD is 0.
      const UINT event = LOWORD(lParam);
      const POINT pt{GET_X_LPARAM(wParam), GET_Y_LPARAM(wParam)};
      switch (event) {
        case NIN_SELECT:
        case NIN_KEYSELECT:
        case WM_LBUTTONUP:
        case WM_LBUTTONDBLCLK:
          RestoreFromTray();
          return 0;
        case WM_CONTEXTMENU:
        case WM_RBUTTONUP:
        case WM_RBUTTONDOWN:
          ShowTrayMenu(&pt);
          return 0;
        default:
          break;
      }
      return 0;
    }
    case WM_DRAWITEM: {
      auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lParam);
      if (dis && dis->CtlID == IDC_CAL_LEGEND) {
        DrawCalendarLegend(dis);
        return TRUE;
      }
      break;
    }
    case WM_CLOSE:
      if (!g_exitRequested && g_cfg.closeToTray) {
        ShowWindow(hwnd, SW_HIDE);
        ShowTrayIcon(g_cfg.systemNotifications);
        SetStatus(L"En bandeja del sistema. Clic en el icono para restaurar o salir.");
        return 0;
      }
      HideTrayIcon();
      DestroyWindow(hwnd);
      return 0;
    case WM_DESTROY:
      KillTimer(hwnd, IDT_ALARM_CHECK);
      KillTimer(hwnd, IDT_AUTO_REFRESH);
      HideTrayIcon();
      if (g_uiFont) {
        DeleteObject(g_uiFont);
        g_uiFont = nullptr;
      }
      if (g_uiFontBold) {
        DeleteObject(g_uiFontBold);
        g_uiFontBold = nullptr;
      }
      if (g_contentFont) {
        DeleteObject(g_contentFont);
        g_contentFont = nullptr;
      }
      if (g_contentFontBold) {
        DeleteObject(g_contentFontBold);
        g_contentFontBold = nullptr;
      }
      PostQuitMessage(0);
      return 0;
  }
  return DefWindowProcW(hwnd, msg, wParam, lParam);
}

}  // namespace

int APIENTRY wWinMain(HINSTANCE hInstance, HINSTANCE, LPWSTR, int nCmdShow) {
  g_inst = hInstance;
  INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES |
                                            ICC_DATE_CLASSES | ICC_WIN95_CLASSES};
  InitCommonControlsEx(&icc);

  LoadSettings();
  g_alarms.LoadFired(FiredAlarmsPath());

  ACCEL accels[] = {
      {FVIRTKEY | FCONTROL, (WORD)'N', IDC_BTN_NEW},
      {FVIRTKEY | FCONTROL, (WORD)'1', IDC_BTN_EVENTS},
      {FVIRTKEY | FCONTROL, (WORD)'2', IDC_BTN_TASKS},
      {FVIRTKEY, VK_F5, IDC_BTN_REFRESH},
      {FVIRTKEY, VK_ESCAPE, IDC_BTN_CLEAR_DAY},
      {FVIRTKEY | FCONTROL, (WORD)'R', IDC_BTN_REFRESH},
  };
  g_accel = CreateAcceleratorTableW(accels, (int)(sizeof(accels) / sizeof(accels[0])));

  WNDCLASSEXW wc{sizeof(wc)};
  wc.style = CS_HREDRAW | CS_VREDRAW;
  wc.lpfnWndProc = WndProc;
  wc.hInstance = hInstance;
  wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
  wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
  wc.lpszClassName = L"ClienteCalDAVMain";
  wc.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_APP));
  wc.hIconSm = wc.hIcon;
  RegisterClassExW(&wc);

  g_main = CreateWindowExW(0, wc.lpszClassName, L"Cliente CalDAV",
                           WS_OVERLAPPEDWINDOW | WS_VISIBLE, CW_USEDEFAULT, CW_USEDEFAULT, 980, 600,
                           nullptr, nullptr, hInstance, nullptr);
  ShowWindow(g_main, nCmdShow);
  UpdateWindow(g_main);
  SyncTrayForNotifications();

  // Reuse saved session when possible; otherwise open the connection dialog.
  const bool canAutoDemo = g_cfg.demoMode;
  bool canAutoLive = !g_cfg.demoMode && !g_calendars.empty();
  if (canAutoLive) {
    for (const auto& cal : g_calendars) {
      if (cal.calendarUrl.empty() || cal.username.empty() || cal.password.empty()) {
        canAutoLive = false;
        break;
      }
    }
  }
  if (canAutoDemo || canAutoLive) {
    g_connected = true;
    if (canAutoDemo) g_demo = std::make_unique<DemoStore>();
    PostMessageW(g_main, WM_COMMAND, IDC_BTN_REFRESH, 0);
  } else {
    PostMessageW(g_main, WM_COMMAND, IDC_BTN_CONNECT, 0);
  }

  MSG msg;
  while (GetMessageW(&msg, nullptr, 0, 0)) {
    if (g_accel && TranslateAcceleratorW(g_main, g_accel, &msg)) continue;
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
  if (g_accel) {
    DestroyAcceleratorTable(g_accel);
    g_accel = nullptr;
  }
  return (int)msg.wParam;
}
