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
#include <commctrl.h>
#include <shlobj.h>
#include <shellapi.h>
#include <string>
#include <vector>
#include <memory>
#include <stdexcept>

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "advapi32.lib")

namespace {

constexpr UINT WM_TRAYICON = WM_APP + 1;
constexpr UINT_PTR IDT_ALARM_CHECK = 1;
constexpr UINT kAlarmCheckMs = 15000;

HINSTANCE g_inst = nullptr;
HWND g_main = nullptr;
HWND g_list = nullptr;
HWND g_status = nullptr;

ConnectionConfig g_cfg;
std::unique_ptr<DemoStore> g_demo;
CalDavClient g_client;
std::vector<CalendarEvent> g_events;
bool g_connected = false;
bool g_trayVisible = false;
bool g_trayPinnedForNotify = false;
bool g_exitRequested = false;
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

void PersistPassword() {
  if (g_cfg.demoMode) return;
  if (g_cfg.rememberPassword && !g_cfg.password.empty() && !g_cfg.username.empty()) {
    SaveStoredPassword(g_cfg.serverUrl, g_cfg.username, g_cfg.password);
  } else if (!g_cfg.username.empty()) {
    DeleteStoredPassword(g_cfg.serverUrl, g_cfg.username);
  }
}

void SaveSettings() {
  const std::wstring path = SettingsPath();
  WritePrivateProfileStringW(L"conexion", L"url", g_cfg.serverUrl.c_str(), path.c_str());
  WritePrivateProfileStringW(L"conexion", L"usuario", g_cfg.username.c_str(), path.c_str());
  WritePrivateProfileStringW(L"conexion", L"calendario", g_cfg.calendarUrl.c_str(), path.c_str());
  WritePrivateProfileStringW(L"conexion", L"demo", g_cfg.demoMode ? L"1" : L"0", path.c_str());
  WritePrivateProfileStringW(L"conexion", L"recordar", g_cfg.rememberPassword ? L"1" : L"0",
                             path.c_str());
  WritePrivateProfileStringW(L"ui", L"bandeja", g_cfg.closeToTray ? L"1" : L"0", path.c_str());
  WritePrivateProfileStringW(L"ui", L"notificaciones", g_cfg.systemNotifications ? L"1" : L"0",
                             path.c_str());
  // Password goes to Windows Credential Manager, never to settings.ini.
  PersistPassword();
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

  g_cfg.password.clear();
  if (g_cfg.rememberPassword && !g_cfg.demoMode && !g_cfg.username.empty()) {
    LoadStoredPassword(g_cfg.serverUrl, g_cfg.username, g_cfg.password);
  }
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
  // Visible toast — tray balloons are often suppressed on Windows 10/11.
  ShowDesktopToast(g_inst, g_main, title, body);

  ShowTrayIcon(true);
  if (!g_trayVisible) return;
  g_nid.uFlags = NIF_INFO | NIF_MESSAGE | NIF_ICON | NIF_TIP;
  g_nid.dwInfoFlags = NIIF_INFO | NIIF_NOSOUND;
  lstrcpynW(g_nid.szInfoTitle, title.c_str(), ARRAYSIZE(g_nid.szInfoTitle));
  lstrcpynW(g_nid.szInfo, body.c_str(), ARRAYSIZE(g_nid.szInfo));
  Shell_NotifyIconW(NIM_MODIFY, &g_nid);
}

void CheckDueAlarms() {
  if (!g_cfg.systemNotifications || !g_connected || g_events.empty()) return;
  auto due = g_alarms.CollectDue(g_events);
  // Stagger multiple toasts slightly via sequential show (each is independent HWND).
  int offsetY = 0;
  for (const auto& d : due) {
    ShowBalloonNotification(d.title, d.body);
    g_alarms.MarkFired(d.key);
    (void)offsetY;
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
  ShowWindow(g_main, SW_SHOW);
  ShowWindow(g_main, SW_RESTORE);
  SetForegroundWindow(g_main);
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

void ShowTrayMenu() {
  POINT pt{};
  GetCursorPos(&pt);
  HMENU menu = CreatePopupMenu();
  AppendMenuW(menu, MF_STRING, IDM_TRAY_RESTORE, L"Restaurar");
  AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(menu, MF_STRING, IDM_TRAY_EXIT, L"Salir");
  SetForegroundWindow(g_main);
  TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, g_main, nullptr);
  DestroyMenu(menu);
  PostMessageW(g_main, WM_NULL, 0, 0);
}

void SetStatus(const std::wstring& text) {
  if (g_status) SetWindowTextW(g_status, text.c_str());
}

void RefreshList() {
  ListView_DeleteAllItems(g_list);
  for (int i = 0; i < (int)g_events.size(); ++i) {
    const auto& ev = g_events[i];
    LVITEMW item{};
    item.mask = LVIF_TEXT | LVIF_PARAM;
    item.iItem = i;
    item.pszText = const_cast<LPWSTR>(ev.title.c_str());
    item.lParam = i;
    ListView_InsertItem(g_list, &item);

    std::wstring start = FormatDisplayDate(ev.startIso, ev.allDay);
    std::wstring end = FormatDisplayDate(ev.endIso, ev.allDay);
    ListView_SetItemText(g_list, i, 1, const_cast<LPWSTR>(start.c_str()));
    ListView_SetItemText(g_list, i, 2, const_cast<LPWSTR>(end.c_str()));
    ListView_SetItemText(g_list, i, 3, const_cast<LPWSTR>(ev.location.c_str()));
    std::wstring avisos =
        ev.alarms.empty() ? L"—" : (std::to_wstring(ev.alarms.size()) + L" aviso(s)");
    ListView_SetItemText(g_list, i, 4, const_cast<LPWSTR>(avisos.c_str()));
  }
}

std::wstring RangeStart() {
  SYSTEMTIME st{};
  GetSystemTime(&st);
  // -30 days roughly via FILETIME
  FILETIME ft{};
  SystemTimeToFileTime(&st, &ft);
  ULARGE_INTEGER u{};
  u.LowPart = ft.dwLowDateTime;
  u.HighPart = ft.dwHighDateTime;
  u.QuadPart -= 30ULL * 86400ULL * 10000000ULL;
  ft.dwLowDateTime = u.LowPart;
  ft.dwHighDateTime = u.HighPart;
  FileTimeToSystemTime(&ft, &st);
  wchar_t buf[40];
  swprintf(buf, 40, L"%04d-%02d-%02dT00:00:00Z", st.wYear, st.wMonth, st.wDay);
  return buf;
}

std::wstring RangeEnd() {
  SYSTEMTIME st{};
  GetSystemTime(&st);
  FILETIME ft{};
  SystemTimeToFileTime(&st, &ft);
  ULARGE_INTEGER u{};
  u.LowPart = ft.dwLowDateTime;
  u.HighPart = ft.dwHighDateTime;
  u.QuadPart += 90ULL * 86400ULL * 10000000ULL;
  ft.dwLowDateTime = u.LowPart;
  ft.dwHighDateTime = u.HighPart;
  FileTimeToSystemTime(&ft, &st);
  wchar_t buf[40];
  swprintf(buf, 40, L"%04d-%02d-%02dT23:59:59Z", st.wYear, st.wMonth, st.wDay);
  return buf;
}

void LoadEvents() {
  try {
    if (g_cfg.demoMode) {
      if (!g_demo) g_demo = std::make_unique<DemoStore>();
      g_events = g_demo->List();
      SetStatus(L"Modo demo — " + std::to_wstring(g_events.size()) + L" eventos (sin servidor).");
    } else {
      g_events = g_client.ListEvents(g_cfg, RangeStart(), RangeEnd());
      if (g_events.empty()) {
        std::wstring msg = g_client.LastError();
        if (msg.empty())
          msg = L"No hay eventos en el rango actual (−30 / +90 días) en:\n" + g_cfg.calendarUrl;
        MessageBoxW(g_main, msg.c_str(), L"Sin eventos", MB_ICONINFORMATION);
        SetStatus(L"0 eventos — " + g_cfg.calendarUrl);
      } else {
        SetStatus(L"Conectado («" +
                  (g_cfg.calendarUrl.size() > 48
                       ? (L"…" + g_cfg.calendarUrl.substr(g_cfg.calendarUrl.size() - 48))
                       : g_cfg.calendarUrl) +
                  L"») — " + std::to_wstring(g_events.size()) + L" eventos.");
      }
    }
    RefreshList();
    CheckDueAlarms();
  } catch (const std::exception& ex) {
    MessageBoxA(g_main, ex.what(), "Error", MB_ICONERROR);
  }
}

int SelectedIndex() {
  int i = ListView_GetNextItem(g_list, -1, LVNI_SELECTED);
  if (i < 0 || i >= (int)g_events.size()) return -1;
  return i;
}

INT_PTR CALLBACK ConnectDlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
  switch (msg) {
    case WM_INITDIALOG: {
      SetDlgItemTextW(hwnd, IDC_URL, g_cfg.serverUrl.c_str());
      SetDlgItemTextW(hwnd, IDC_USER, g_cfg.username.c_str());
      SetDlgItemTextW(hwnd, IDC_PASS, g_cfg.password.c_str());
      CheckDlgButton(hwnd, IDC_DEMO, g_cfg.demoMode ? BST_CHECKED : BST_UNCHECKED);
      CheckDlgButton(hwnd, IDC_REMEMBER_PASS,
                     g_cfg.rememberPassword ? BST_CHECKED : BST_UNCHECKED);
      SetWindowTextW(hwnd, L"Conexión CalDAV");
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
        GetDlgItemTextW(hwnd, IDC_URL, buf, 1024);
        g_cfg.serverUrl = buf;
        GetDlgItemTextW(hwnd, IDC_USER, buf, 1024);
        g_cfg.username = buf;
        GetDlgItemTextW(hwnd, IDC_PASS, buf, 1024);
        g_cfg.password = buf;
        SecureZeroMemory(buf, sizeof(buf));
        g_cfg.demoMode = IsDlgButtonChecked(hwnd, IDC_DEMO) == BST_CHECKED;
        g_cfg.rememberPassword = IsDlgButtonChecked(hwnd, IDC_REMEMBER_PASS) == BST_CHECKED;

        if (g_cfg.demoMode) {
          g_demo = std::make_unique<DemoStore>();
          g_cfg.calendarUrl = L"demo://";
          g_connected = true;
          // Demo does not need a stored password.
          if (!g_cfg.username.empty())
            DeleteStoredPassword(g_cfg.serverUrl, g_cfg.username);
          SaveSettings();
          EndDialog(hwnd, IDOK);
          return TRUE;
        }

        if (g_cfg.serverUrl.empty() || g_cfg.username.empty()) {
          MessageBoxW(hwnd, L"Indique URL y usuario, o active modo demo.", L"Conexión",
                      MB_ICONINFORMATION);
          return TRUE;
        }
        if (g_cfg.password.empty()) {
          // Retry vault in case URL/user changed since last load.
          LoadStoredPassword(g_cfg.serverUrl, g_cfg.username, g_cfg.password);
        }
        if (g_cfg.password.empty()) {
          MessageBoxW(hwnd, L"Indique la contraseña (o active «Recordar contraseña» tras conectar).",
                      L"Conexión", MB_ICONINFORMATION);
          return TRUE;
        }

        SetCursor(LoadCursor(nullptr, IDC_WAIT));
        auto result = g_client.Connect(g_cfg);
        SetCursor(LoadCursor(nullptr, IDC_ARROW));
        if (!result.ok) {
          MessageBoxW(hwnd, result.error.c_str(), L"Conexión fallida", MB_ICONERROR);
          return TRUE;
        }
        g_cfg.calendarUrl = result.calendarUrl;
        g_connected = true;
        SaveSettings();
        std::wstring msg = L"Calendario: " + result.calendarDisplayName + L"\n\nURL de colección:\n" +
                           result.calendarUrl +
                           L"\n\nSi no aparecen eventos, compruebe que esta URL sea la del "
                           L"calendario (no solo la raíz del servidor) y pulse Actualizar.";
        if (!g_client.LastError().empty())
          msg += L"\n\n" + g_client.LastError();
        if (g_cfg.rememberPassword)
          msg += L"\n\nLa contraseña se guardó de forma segura en el Administrador de "
                 L"credenciales de Windows.";
        MessageBoxW(hwnd, msg.c_str(), L"Conexión", MB_ICONINFORMATION);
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
  if (DialogBoxParamW(g_inst, MAKEINTRESOURCEW(IDD_CONNECT), g_main, ConnectDlgProc, 0) == IDOK) {
    LoadEvents();
  }
}

INT_PTR CALLBACK OptionsDlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM) {
  switch (msg) {
    case WM_INITDIALOG:
      CheckDlgButton(hwnd, IDC_OPT_CLOSE_TO_TRAY,
                     g_cfg.closeToTray ? BST_CHECKED : BST_UNCHECKED);
      CheckDlgButton(hwnd, IDC_OPT_SYSTEM_NOTIFY,
                     g_cfg.systemNotifications ? BST_CHECKED : BST_UNCHECKED);
      return TRUE;
    case WM_COMMAND: {
      const int id = LOWORD(wParam);
      if (id == IDC_OPT_CANCEL || id == IDCANCEL) {
        EndDialog(hwnd, IDCANCEL);
        return TRUE;
      }
      if (id == IDC_OPT_OK || id == IDOK) {
        g_cfg.closeToTray = IsDlgButtonChecked(hwnd, IDC_OPT_CLOSE_TO_TRAY) == BST_CHECKED;
        g_cfg.systemNotifications =
            IsDlgButtonChecked(hwnd, IDC_OPT_SYSTEM_NOTIFY) == BST_CHECKED;
        SaveSettings();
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
  CalendarEvent ev;
  ev.title = L"Nuevo evento";
  SYSTEMTIME st{};
  GetLocalTime(&st);
  wchar_t buf[40];
  swprintf(buf, 40, L"%04d-%02d-%02dT%02d:00", st.wYear, st.wMonth, st.wDay,
           (st.wHour + 1) % 24);
  ev.startIso = buf;
  swprintf(buf, 40, L"%04d-%02d-%02dT%02d:00", st.wYear, st.wMonth, st.wDay,
           (st.wHour + 2) % 24);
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
      g_client.PutEvent(g_cfg, ev);
    }
    LoadEvents();
    SetStatus(L"Evento creado.");
  } catch (const std::exception& ex) {
    MessageBoxA(g_main, ex.what(), "Error al crear", MB_ICONERROR);
  }
}

void DoEdit() {
  int idx = SelectedIndex();
  if (idx < 0) {
    MessageBoxW(g_main, L"Seleccione un evento.", L"Editar", MB_ICONINFORMATION);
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
      g_client.UpdateEvent(g_cfg, ev);
    }
    LoadEvents();
    SetStatus(L"Evento actualizado.");
  } catch (const std::exception& ex) {
    MessageBoxA(g_main, ex.what(), "Error al editar", MB_ICONERROR);
  }
}

void DoDelete() {
  int idx = SelectedIndex();
  if (idx < 0) {
    MessageBoxW(g_main, L"Seleccione un evento.", L"Eliminar", MB_ICONINFORMATION);
    return;
  }
  std::wstring q = L"¿Eliminar «" + g_events[idx].title + L"»?";
  if (MessageBoxW(g_main, q.c_str(), L"Eliminar evento", MB_YESNO | MB_ICONWARNING) != IDYES)
    return;
  try {
    if (g_cfg.demoMode) {
      g_demo->Delete(g_events[idx].uid);
    } else {
      g_client.RemoveEvent(g_cfg, g_events[idx]);
    }
    LoadEvents();
    SetStatus(L"Evento eliminado.");
  } catch (const std::exception& ex) {
    MessageBoxA(g_main, ex.what(), "Error al eliminar", MB_ICONERROR);
  }
}

void Layout(HWND hwnd) {
  RECT rc{};
  GetClientRect(hwnd, &rc);
  const int pad = 8;
  const int btnH = 28;
  const int btnW = 110;
  const int statusH = 22;
  int x = pad;
  int y = pad;
  HWND btns[] = {
      GetDlgItem(hwnd, IDC_BTN_CONNECT), GetDlgItem(hwnd, IDC_BTN_REFRESH),
      GetDlgItem(hwnd, IDC_BTN_NEW),     GetDlgItem(hwnd, IDC_BTN_EDIT),
      GetDlgItem(hwnd, IDC_BTN_DELETE),  GetDlgItem(hwnd, IDC_BTN_OPTIONS),
  };
  for (HWND b : btns) {
    if (b) {
      MoveWindow(b, x, y, btnW, btnH, TRUE);
      x += btnW + 6;
    }
  }
  y += btnH + pad;
  if (g_list)
    MoveWindow(g_list, pad, y, rc.right - 2 * pad, rc.bottom - y - statusH - pad, TRUE);
  if (g_status)
    MoveWindow(g_status, pad, rc.bottom - statusH - 2, rc.right - 2 * pad, statusH, TRUE);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
  switch (msg) {
    case WM_CREATE: {
      CreateWindowW(L"BUTTON", L"Conectar…", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, 0, 0,
                    hwnd, (HMENU)(INT_PTR)IDC_BTN_CONNECT, g_inst, nullptr);
      CreateWindowW(L"BUTTON", L"Actualizar", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, 0, 0,
                    hwnd, (HMENU)(INT_PTR)IDC_BTN_REFRESH, g_inst, nullptr);
      CreateWindowW(L"BUTTON", L"Nuevo evento", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, 0, 0,
                    hwnd, (HMENU)(INT_PTR)IDC_BTN_NEW, g_inst, nullptr);
      CreateWindowW(L"BUTTON", L"Editar", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, 0, 0, hwnd,
                    (HMENU)(INT_PTR)IDC_BTN_EDIT, g_inst, nullptr);
      CreateWindowW(L"BUTTON", L"Eliminar", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, 0, 0,
                    hwnd, (HMENU)(INT_PTR)IDC_BTN_DELETE, g_inst, nullptr);
      CreateWindowW(L"BUTTON", L"Opciones…", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, 0, 0,
                    hwnd, (HMENU)(INT_PTR)IDC_BTN_OPTIONS, g_inst, nullptr);

      g_list = CreateWindowW(WC_LISTVIEWW, L"",
                             WS_CHILD | WS_VISIBLE | WS_BORDER | LVS_REPORT | LVS_SINGLESEL |
                                 LVS_SHOWSELALWAYS,
                             0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_LIST, g_inst, nullptr);
      ListView_SetExtendedListViewStyle(g_list, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES);

      LVCOLUMNW col{};
      col.mask = LVCF_TEXT | LVCF_WIDTH;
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

      g_status = CreateWindowW(L"STATIC", L"No conectado. Pulse Conectar… o use modo demo.",
                               WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 0, 0, 0, hwnd,
                               (HMENU)(INT_PTR)IDC_STATUS, g_inst, nullptr);

      NONCLIENTMETRICSW ncm{sizeof(ncm)};
      SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0);
      HFONT font = CreateFontIndirectW(&ncm.lfMessageFont);
      EnumChildWindows(
          hwnd,
          [](HWND child, LPARAM lp) -> BOOL {
            SendMessageW(child, WM_SETFONT, (WPARAM)lp, TRUE);
            return TRUE;
          },
          (LPARAM)font);

      Layout(hwnd);
      SetTimer(hwnd, IDT_ALARM_CHECK, kAlarmCheckMs, nullptr);
      return 0;
    }
    case WM_TIMER:
      if (wParam == IDT_ALARM_CHECK) {
        CheckDueAlarms();
        return 0;
      }
      break;
    case WM_SIZE:
      Layout(hwnd);
      return 0;
    case WM_COMMAND: {
      switch (LOWORD(wParam)) {
        case IDC_BTN_CONNECT:
          DoConnect();
          break;
        case IDC_BTN_REFRESH:
          if (g_connected)
            LoadEvents();
          else
            DoConnect();
          break;
        case IDC_BTN_NEW:
          DoNew();
          break;
        case IDC_BTN_EDIT:
          DoEdit();
          break;
        case IDC_BTN_DELETE:
          DoDelete();
          break;
        case IDC_BTN_OPTIONS:
          DoOptions();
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
      if (nm->idFrom == IDC_LIST && nm->code == NM_DBLCLK) {
        DoEdit();
        return 0;
      }
      break;
    }
    case WM_TRAYICON: {
      if (lParam == WM_LBUTTONDBLCLK || lParam == WM_LBUTTONUP) {
        RestoreFromTray();
        return 0;
      }
      if (lParam == WM_RBUTTONUP || lParam == WM_CONTEXTMENU) {
        ShowTrayMenu();
        return 0;
      }
      return 0;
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
      HideTrayIcon();
      PostQuitMessage(0);
      return 0;
  }
  return DefWindowProcW(hwnd, msg, wParam, lParam);
}

}  // namespace

int APIENTRY wWinMain(HINSTANCE hInstance, HINSTANCE, LPWSTR, int nCmdShow) {
  g_inst = hInstance;
  INITCOMMONCONTROLSEX icc{sizeof(icc),
                           ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES | ICC_DATE_CLASSES};
  InitCommonControlsEx(&icc);

  LoadSettings();
  g_alarms.LoadFired(FiredAlarmsPath());

  WNDCLASSEXW wc{sizeof(wc)};
  wc.style = CS_HREDRAW | CS_VREDRAW;
  wc.lpfnWndProc = WndProc;
  wc.hInstance = hInstance;
  wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
  wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
  wc.lpszClassName = L"ClienteCalDAVMain";
  wc.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_APP));
  wc.hIconSm = wc.hIcon;
  RegisterClassExW(&wc);

  g_main = CreateWindowExW(0, wc.lpszClassName, L"Cliente CalDAV",
                           WS_OVERLAPPEDWINDOW | WS_VISIBLE, CW_USEDEFAULT, CW_USEDEFAULT, 860, 520,
                           nullptr, nullptr, hInstance, nullptr);
  ShowWindow(g_main, nCmdShow);
  UpdateWindow(g_main);
  SyncTrayForNotifications();

  // Reuse saved session when possible; otherwise open the connection dialog.
  const bool canAutoDemo = g_cfg.demoMode;
  const bool canAutoLive = !g_cfg.demoMode && !g_cfg.calendarUrl.empty() &&
                           !g_cfg.username.empty() && !g_cfg.password.empty();
  if (canAutoDemo || canAutoLive) {
    g_connected = true;
    if (canAutoDemo) g_demo = std::make_unique<DemoStore>();
    PostMessageW(g_main, WM_COMMAND, IDC_BTN_REFRESH, 0);
  } else {
    PostMessageW(g_main, WM_COMMAND, IDC_BTN_CONNECT, 0);
  }

  MSG msg;
  while (GetMessageW(&msg, nullptr, 0, 0)) {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
  return (int)msg.wParam;
}
