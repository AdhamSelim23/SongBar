// Puts a test box on the taskbar and logs what happens to it.
//   taskbar_test [child|overlay] [selftest]
// child   = attached inside the taskbar window; overlay = topmost window above it.
// Click the box to log clicks; right-click it to quit.
#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>
#include <cstdarg>
#include <cstdio>
#include <string>
#include <string_view>

static bool g_child = true;
static HWND g_box, g_controller;
static UINT g_taskbarCreated;
static int g_hover = -1, g_clicks[3];
static std::string g_lastState;

static void Log(const char* fmt, ...) {
    static const ULONGLONG start = GetTickCount64();
    printf("[%6llu ms] ", GetTickCount64() - start);
    va_list a;
    va_start(a, fmt);
    vprintf(fmt, a);
    va_end(a);
    putchar('\n');
    fflush(stdout);
}

static HWND Taskbar() { return FindWindowW(L"Shell_TrayWnd", nullptr); }

static SIZE BoxSize() {
    HWND bar = Taskbar();
    RECT r{};
    GetClientRect(bar, &r);
    return {MulDiv(260, GetDpiForWindow(bar), 96), r.bottom};
}

// Half-transparent label area, then three opaque buttons.
static void Draw() {
    SIZE sz = BoxSize();
    if (sz.cx <= 0 || sz.cy <= 0) return;
    BITMAPINFO bi{{sizeof(BITMAPINFOHEADER), sz.cx, -sz.cy, 1, 32, BI_RGB}};
    DWORD* px = nullptr;
    HDC dc = CreateCompatibleDC(nullptr);
    HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, reinterpret_cast<void**>(&px), nullptr, 0);
    if (bmp) {
        HGDIOBJ old = SelectObject(dc, bmp);
        const int split = sz.cx / 2, btn = (sz.cx - split) / 3;
        for (int y = 0; y < sz.cy; y++)
            for (int x = 0; x < sz.cx; x++) {
                DWORD c = 0x80006020;  // premultiplied, 50% green
                if (x >= split) {
                    int i = (x - split) / btn;
                    if (i > 2) i = 2;
                    c = i == g_hover ? 0xFF1DB954 : (i % 2 ? 0xFF404040 : 0xFF606060);
                }
                px[y * sz.cx + x] = c;
            }
        POINT src{};
        BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        if (!UpdateLayeredWindow(g_box, nullptr, nullptr, &sz, dc, &src, 0, &bf, ULW_ALPHA))
            Log("UpdateLayeredWindow FAILED, error %lu", GetLastError());
        SelectObject(dc, old);
        DeleteObject(bmp);
    }
    DeleteDC(dc);
}

static int HitButton(int x) {
    SIZE sz = BoxSize();
    const int split = sz.cx / 2, btn = (sz.cx - split) / 3;
    if (x < split || btn <= 0) return -1;
    int i = (x - split) / btn;
    return i > 2 ? 2 : i;
}

static void Place() {
    RECT bar{};
    GetWindowRect(Taskbar(), &bar);
    SIZE sz = BoxSize();
    SetWindowPos(g_box, g_child ? HWND_TOP : HWND_TOPMOST, g_child ? 0 : bar.left, g_child ? 0 : bar.top,
                 sz.cx, sz.cy, SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

static LRESULT CALLBACK BoxProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_MOUSEMOVE: {
        TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, h, 0};
        TrackMouseEvent(&t);
        if (int i = HitButton(GET_X_LPARAM(l)); i != g_hover) { g_hover = i; Draw(); }
        return 0;
    }
    case WM_MOUSELEAVE: g_hover = -1; Draw(); return 0;
    case WM_LBUTTONUP:
        if (int i = HitButton(GET_X_LPARAM(l)); i >= 0) Log("click on button %d (total %d)", i, ++g_clicks[i]);
        else Log("click on label");
        return 0;
    case WM_RBUTTONUP: PostMessageW(g_controller, WM_CLOSE, 0, 0); return 0;
    case WM_DPICHANGED_AFTERPARENT: Log("DPI changed to %u", GetDpiForWindow(h)); Place(); Draw(); return 0;
    case WM_DESTROY: Log("box destroyed"); g_box = nullptr; return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

static bool CreateBox() {
    HWND bar = Taskbar();
    if (!bar) { Log("no taskbar found"); return false; }
    g_box = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | (g_child ? 0 : WS_EX_TOPMOST),
                            L"TaskbarTestBox", L"", WS_POPUP, 0, 0, 10, 10, nullptr, nullptr,
                            GetModuleHandleW(nullptr), nullptr);
    if (!g_box) { Log("CreateWindowEx FAILED, error %lu", GetLastError()); return false; }
    if (g_child) {
        SetWindowLongPtrW(g_box, GWL_STYLE, WS_CHILD);
        if (!SetParent(g_box, bar)) { Log("SetParent FAILED, error %lu", GetLastError()); return false; }
    }
    Place();
    Draw();
    RECT r{}, b{};
    GetWindowRect(g_box, &r);
    GetWindowRect(bar, &b);
    Log("%s mode: box %ld,%ld-%ld,%ld  taskbar %ld,%ld-%ld,%ld  dpi %u  attached=%d", g_child ? "child" : "overlay",
        r.left, r.top, r.right, r.bottom, b.left, b.top, b.right, b.bottom, GetDpiForWindow(bar),
        GetAncestor(g_box, GA_PARENT) == bar);
    return true;
}

static POINT ButtonCenter(int i) {
    SIZE sz = BoxSize();
    RECT r{};
    GetWindowRect(g_box, &r);
    const int split = sz.cx / 2, btn = (sz.cx - split) / 3;
    return {r.left + split + btn * i + btn / 2, r.top + sz.cy / 2};
}

// "reachable" = a mouse click at the box's middle button would land on the box.
static std::string State() {
    if (!g_box) return "no box";
    HWND at = WindowFromPoint(ButtonCenter(1));
    wchar_t top[80]{}, fg[80]{};
    GetClassNameW(at, top, 80);
    GetClassNameW(GetForegroundWindow(), fg, 80);
    RECT r{};
    GetWindowRect(g_box, &r);
    char buf[320];
    snprintf(buf, sizeof buf, "visible=%d reachable=%d pos=%ld,%ld on-top=%ls foreground=%ls", IsWindowVisible(g_box),
             at == g_box, r.left, r.top, top, fg);
    return buf;
}

static LRESULT CALLBACK ControllerProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == g_taskbarCreated && m) {
        Log("Explorer restarted, recreating box");
        if (g_box) DestroyWindow(g_box);
        CreateBox();
        return 0;
    }
    switch (m) {
    case WM_TIMER:
        if (auto s = State(); s != g_lastState) { g_lastState = s; Log("%s", s.c_str()); }
        return 0;
    case WM_DISPLAYCHANGE: Log("display changed"); if (g_box) { Place(); Draw(); } return 0;
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_DESTROY: if (g_box) DestroyWindow(g_box); PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

static void Pump(DWORD ms) {
    const ULONGLONG end = GetTickCount64() + ms;
    for (ULONGLONG now; (now = GetTickCount64()) < end;) {
        MsgWaitForMultipleObjects(0, nullptr, FALSE, static_cast<DWORD>(end - now), QS_ALLINPUT);
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
    }
}

static void TapWinKey() {
    INPUT in[2]{};
    in[0].type = in[1].type = INPUT_KEYBOARD;
    in[0].ki.wVk = in[1].ki.wVk = VK_LWIN;
    in[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2, in, sizeof(INPUT));
}

// Clicks only our own box, opens and closes Start, then shows a fullscreen window for 1.5 s.
static void SelfTest() {
    Pump(700);
    Log("-- real mouse clicks");
    POINT saved{};
    GetCursorPos(&saved);
    for (int i = 0; i < 3; i++) {
        POINT p = ButtonCenter(i);
        SetCursorPos(p.x, p.y);
        Pump(150);
        if (WindowFromPoint(p) != g_box) { Log("button %d is covered, not clicking", i); continue; }
        INPUT in[2]{};
        in[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
        in[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
        SendInput(2, in, sizeof(INPUT));
        Pump(250);
    }
    SetCursorPos(saved.x, saved.y);
    Log("clicks received: %d %d %d", g_clicks[0], g_clicks[1], g_clicks[2]);

    Log("-- Start menu open");
    TapWinKey();
    Pump(1500);
    Log("%s", State().c_str());
    TapWinKey();
    Pump(1000);
    Log("-- Start menu closed: %s", State().c_str());

    // Not STATIC: that class is click-through and would make the box look reachable.
    HWND fs = CreateWindowExW(0, L"TaskbarTestFullscreen", L"fullscreen test", WS_POPUP | WS_VISIBLE, 0, 0,
                              GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN), nullptr, nullptr, nullptr, nullptr);
    SetForegroundWindow(fs);
    Pump(1500);
    Log("-- fullscreen (want reachable=0): %s", State().c_str());
    DestroyWindow(fs);
    Pump(1000);
    Log("-- fullscreen closed (want reachable=1): %s", State().c_str());
}

int main(int argc, char** argv) {
    bool selftest = false;
    for (int i = 1; i < argc; i++) {
        std::string_view a = argv[i];
        if (a == "overlay") g_child = false;
        if (a == "selftest") selftest = true;
    }
    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSW c{};
    c.hInstance = inst;
    c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    c.lpfnWndProc = BoxProc;
    c.lpszClassName = L"TaskbarTestBox";
    RegisterClassW(&c);
    c.lpfnWndProc = ControllerProc;
    c.lpszClassName = L"TaskbarTestController";
    RegisterClassW(&c);

    c.lpfnWndProc = DefWindowProcW;
    c.lpszClassName = L"TaskbarTestFullscreen";
    c.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    RegisterClassW(&c);

    // Explorer broadcasts this only to top-level windows, so the child box cannot receive it itself.
    g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    g_controller = CreateWindowExW(WS_EX_TOOLWINDOW, L"TaskbarTestController", L"", WS_POPUP, 0, 0, 0, 0, nullptr,
                                   nullptr, inst, nullptr);
    if (!CreateBox()) return 1;
    SetTimer(g_controller, 1, 250, nullptr);
    if (selftest) SelfTest();
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) { TranslateMessage(&m); DispatchMessageW(&m); }
    return 0;
}
