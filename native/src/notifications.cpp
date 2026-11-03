#include "notifications.h"
#include "ical.h"

#include <filesystem>
#include <fstream>
#include <windows.h>

namespace {

ULONGLONG FileTimeToUll(const FILETIME& ft) {
  ULARGE_INTEGER u{};
  u.LowPart = ft.dwLowDateTime;
  u.HighPart = ft.dwHighDateTime;
  return u.QuadPart;
}

bool LocalSystemTimeToUtcFileTime(const SYSTEMTIME& local, FILETIME& utcOut) {
  SYSTEMTIME utc{};
  if (!TzSpecificLocalTimeToSystemTime(nullptr, &local, &utc)) return false;
  return SystemTimeToFileTime(&utc, &utcOut) != FALSE;
}

constexpr ULONGLONG k100nsPerSec = 10000000ULL;
// Keep due until 10 minutes after event start so a missed timer tick still notifies.
constexpr ULONGLONG kKeepAfterStartSec = 10 * 60;

constexpr UINT_PTR IDT_TOAST_CLOSE = 1;
constexpr wchar_t kToastClass[] = L"ClienteCalDAVToast";

struct ToastState {
  std::wstring title;
  std::wstring body;
  HFONT titleFont = nullptr;
  HFONT bodyFont = nullptr;
};

LRESULT CALLBACK ToastWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
  auto* st = reinterpret_cast<ToastState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  switch (msg) {
    case WM_CREATE: {
      auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
      st = reinterpret_cast<ToastState*>(cs->lpCreateParams);
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)st);
      st->titleFont = CreateFontW(18, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                  DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                  CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
      st->bodyFont = CreateFontW(15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                 OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                 DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
      SetTimer(hwnd, IDT_TOAST_CLOSE, 12000, nullptr);
      return 0;
    }
    case WM_TIMER:
      if (wParam == IDT_TOAST_CLOSE) {
        DestroyWindow(hwnd);
        return 0;
      }
      break;
    case WM_LBUTTONUP:
    case WM_RBUTTONUP:
      DestroyWindow(hwnd);
      return 0;
    case WM_PAINT: {
      PAINTSTRUCT ps{};
      HDC hdc = BeginPaint(hwnd, &ps);
      RECT rc{};
      GetClientRect(hwnd, &rc);
      HBRUSH bg = CreateSolidBrush(RGB(32, 48, 72));
      FillRect(hdc, &rc, bg);
      DeleteObject(bg);
      SetBkMode(hdc, TRANSPARENT);
      SetTextColor(hdc, RGB(255, 255, 255));
      RECT titleRc = rc;
      titleRc.left += 14;
      titleRc.top += 12;
      titleRc.right -= 14;
      titleRc.bottom = titleRc.top + 28;
      HFONT old = (HFONT)SelectObject(hdc, st && st->titleFont ? st->titleFont : GetStockObject(DEFAULT_GUI_FONT));
      if (st) DrawTextW(hdc, st->title.c_str(), -1, &titleRc, DT_LEFT | DT_END_ELLIPSIS | DT_SINGLELINE);
      RECT bodyRc = rc;
      bodyRc.left += 14;
      bodyRc.top = titleRc.bottom + 2;
      bodyRc.right -= 14;
      bodyRc.bottom -= 12;
      if (st && st->bodyFont) SelectObject(hdc, st->bodyFont);
      SetTextColor(hdc, RGB(220, 230, 240));
      if (st) DrawTextW(hdc, st->body.c_str(), -1, &bodyRc, DT_LEFT | DT_WORDBREAK | DT_END_ELLIPSIS);
      SelectObject(hdc, old);
      EndPaint(hwnd, &ps);
      return 0;
    }
    case WM_DESTROY:
      KillTimer(hwnd, IDT_TOAST_CLOSE);
      if (st) {
        if (st->titleFont) DeleteObject(st->titleFont);
        if (st->bodyFont) DeleteObject(st->bodyFont);
        delete st;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
      }
      return 0;
  }
  return DefWindowProcW(hwnd, msg, wParam, lParam);
}

}  // namespace

std::wstring AlarmNotifier::MakeKey(const CalendarEvent& ev, const EventAlarm& alarm) {
  return ev.uid + L"|" + std::to_wstring(alarm.minutesBefore) + L"|" + ev.startIso;
}

void AlarmNotifier::LoadFired(const std::wstring& path) {
  fired_.clear();
  std::ifstream in{std::filesystem::path(path)};
  if (!in) return;
  std::string line;
  while (std::getline(in, line)) {
    if (line.empty()) continue;
    fired_.insert(Utf8ToWide(line));
  }
}

void AlarmNotifier::SaveFired(const std::wstring& path) const {
  std::ofstream out{std::filesystem::path(path), std::ios::trunc};
  if (!out) return;
  size_t n = 0;
  for (const auto& k : fired_) {
    if (n++ >= 400) break;
    out << WideToUtf8(k) << '\n';
  }
}

void AlarmNotifier::MarkFired(const std::wstring& key) {
  fired_.insert(key);
}

std::vector<AlarmNotifier::DueAlarm> AlarmNotifier::CollectDue(
    const std::vector<CalendarEvent>& events) {
  std::vector<DueAlarm> due;
  FILETIME nowFt{};
  GetSystemTimeAsFileTime(&nowFt);
  const ULONGLONG now = FileTimeToUll(nowFt);

  for (const auto& ev : events) {
    if (ev.alarms.empty() || ev.startIso.empty()) continue;

    SYSTEMTIME startLocal{};
    bool hasTime = false;
    if (!IsoToLocalSystemTime(ev.startIso, startLocal, hasTime)) continue;
    if (ev.allDay) {
      startLocal.wHour = 9;
      startLocal.wMinute = 0;
      startLocal.wSecond = 0;
      startLocal.wMilliseconds = 0;
    }

    FILETIME startUtcFt{};
    if (!LocalSystemTimeToUtcFileTime(startLocal, startUtcFt)) continue;
    const ULONGLONG startUtc = FileTimeToUll(startUtcFt);

    for (const auto& alarm : ev.alarms) {
      const int mins = alarm.minutesBefore < 0 ? 0 : alarm.minutesBefore;
      const ULONGLONG fireUtc =
          startUtc - static_cast<ULONGLONG>(mins) * 60ULL * k100nsPerSec;
      if (now < fireUtc) continue;
      if (now > startUtc + kKeepAfterStartSec * k100nsPerSec) continue;

      const std::wstring key = MakeKey(ev, alarm);
      if (fired_.count(key)) continue;

      DueAlarm d;
      d.key = key;
      d.title = ev.title.empty() ? L"(Sin título)" : ev.title;
      d.body = FormatAlarmLabel(alarm);
      const std::wstring when = FormatDisplayDate(ev.startIso, ev.allDay);
      if (!when.empty()) d.body += L" · Inicio: " + when;
      if (!ev.location.empty()) d.body += L" · " + ev.location;
      due.push_back(std::move(d));
    }
  }
  return due;
}

void ShowDesktopToast(HINSTANCE inst, HWND owner, const std::wstring& title,
                      const std::wstring& body) {
  static bool registered = false;
  if (!registered) {
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = ToastWndProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName = kToastClass;
    RegisterClassExW(&wc);
    registered = true;
  }

  const int width = 360;
  const int height = 100;
  RECT work{};
  SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
  const int x = work.right - width - 16;
  const int y = work.bottom - height - 16;

  auto* state = new ToastState{title, body, nullptr, nullptr};
  HWND hwnd =
      CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kToastClass, L"",
                      WS_POPUP | WS_VISIBLE | WS_BORDER, x, y, width, height, owner, nullptr, inst,
                      state);
  if (!hwnd) {
    delete state;
    return;
  }
  ShowWindow(hwnd, SW_SHOWNOACTIVATE);
  UpdateWindow(hwnd);
  MessageBeep(MB_ICONINFORMATION);
}
