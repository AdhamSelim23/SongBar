// SongBar: shows the current Spotify song inside the Windows taskbar.
#include "launcher.h"
#include "media.h"
#include "obstacles.h"
#include "settings.h"
#include <windowsx.h>
#include <shellapi.h>
#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>

static constexpr UINT WM_APP_MEDIA = WM_APP + 1, WM_APP_LAYOUT = WM_APP + 2, WM_APP_TRAY = WM_APP + 3,
                      WM_APP_BUTTONS = WM_APP + 4;
static constexpr UINT_PTR kHideTimer = 1, kTrimTimer = 2, kButtonsTimer = 3;
static constexpr UINT kMenuStartup = 1, kMenuExit = 2, kMenuLeft = 10, kMenuTray = 11, kMenuDrag = 12, kMenuIdleTray = 20,
                      kMenuIdleLauncher = 21, kMenuOpen = 22, kMenuBrowsers = 100;
static constexpr wchar_t kBoxClass[] = L"SongBarWidget", kControllerClass[] = L"SongBarController";

static HWND g_controller;  // hidden top-level window: broadcasts, timers, menu
static HWND g_box;         // the visible widget, a child of the taskbar
static HWINEVENTHOOK g_hook;
static UINT g_taskbarCreated;
static MediaState g_state;
// Song: full widget. Launcher and Tray: Spotify is closed.
enum class View { Starting, Song, Launcher, Tray };
static View g_view = View::Starting;
static bool g_trayIcon, g_layoutPending;
static int g_hover = -1, g_pressed = -1;
static bool g_moveMode, g_dragging;  // move mode: the next drag repositions the widget
static int g_grabX, g_wantedX;
static std::vector<Span> g_buttons;  // Start, search, app and tray buttons, as last looked up
static bool g_buttonsKnown, g_lookupRunning, g_lookupAgain;
static UINT g_shellHook;

struct Layout {
    int dpi = 96, x = 0, maxX = 0, w = 0, h = 0;
    bool fits = true;
    RECT art{}, text{}, btn[3]{};
};
static Layout g_layout;

static HWND Taskbar() { return FindWindowW(L"Shell_TrayWnd", nullptr); }

// ---------------------------------------------------------------- layout

static Layout ComputeLayout(HWND bar) {
    Layout l;
    l.dpi = static_cast<int>(GetDpiForWindow(bar));
    auto px = [&](int v) { return MulDiv(v, l.dpi, 96); };
    RECT rc{};
    GetClientRect(bar, &rc);
    l.h = rc.bottom;
    const int art = std::max(1, std::min(px(32), l.h - px(8))), btn = std::min(px(32), l.h);

    // Never go past the system tray.
    int right = rc.right;
    RECT tray{};
    HWND t = FindWindowExW(bar, nullptr, L"TrayNotifyWnd", nullptr);
    if (t && GetWindowRect(t, &tray)) {
        MapWindowPoints(nullptr, bar, reinterpret_cast<POINT*>(&tray), 2);
        right = tray.left;
    }
    std::vector<Span> taken = FindOtherWidgets(bar);
    taken.insert(taken.end(), g_buttons.begin(), g_buttons.end());
    Anchor anchor = Anchor::Right;
    if (GetPosition() == Position::Custom) anchor = Anchor::Exact;
    if (GetPosition() == Position::Left && TaskbarLeftIsFree()) anchor = Anchor::Left;
    const int exactX = px(GetCustomX());

    // Full text if there is room, then shortened text, then no text.
    const int bare = px(8) + art + px(8) + 3 * btn + px(6), textGap = px(3);
    Placement p;
    if (g_view == View::Launcher) {
        p = Place(taken, right, anchor, exactX, px(8) + art + px(8), px(8) + art + px(8));
    } else {
        p = Place(taken, right, anchor, exactX, bare + px(80) - textGap, bare + px(110) - textGap);
        if (!p.fits) p = Place(taken, right, anchor, exactX, bare, bare);
    }
    l.fits = p.fits;
    l.x = p.x;
    l.w = p.width;
    l.maxX = std::max(0, right - l.w);

    int x = px(8);
    l.art = {x, (l.h - art) / 2, x + art, (l.h - art) / 2 + art};
    if (g_view == View::Launcher) {
        l.btn[0] = l.art;
    } else {
        x += art + px(8);
        const int textWidth = l.w > bare ? l.w - bare + textGap : 0;
        l.text = {x, 0, x + textWidth, l.h};
        if (textWidth) x += textWidth - textGap;  // the glyphs have built-in padding, so overlap slightly
        for (RECT& b : l.btn) {
            b = {x, (l.h - btn) / 2, x + btn, (l.h - btn) / 2 + btn};
            x += btn;
        }
    }
    return l;
}

// ---------------------------------------------------------------- drawing

struct Surface {
    int w, h;
    HDC dc = nullptr;
    HBITMAP bmp = nullptr;
    HGDIOBJ old = nullptr;
    uint32_t* px = nullptr;
    Surface(int w_, int h_) : w(w_), h(h_) {
        BITMAPINFO bi{{sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB}};
        dc = CreateCompatibleDC(nullptr);
        bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, reinterpret_cast<void**>(&px), nullptr, 0);
        if (bmp) old = SelectObject(dc, bmp);
    }
    ~Surface() {
        if (bmp) { SelectObject(dc, old); DeleteObject(bmp); }
        DeleteDC(dc);
    }
    Surface(const Surface&) = delete;
    Surface& operator=(const Surface&) = delete;
};

// Blends premultiplied `src`, scaled by coverage 0..1, over `dst`.
static void Blend(uint32_t& dst, uint32_t src, float cov) {
    const float keep = 1.0f - (src >> 24) / 255.0f * cov;
    uint32_t out = 0;
    for (int shift = 0; shift < 32; shift += 8) {
        float v = ((src >> shift) & 255) * cov + ((dst >> shift) & 255) * keep;
        out |= static_cast<uint32_t>(std::min(255.0f, v + 0.5f)) << shift;
    }
    dst = out;
}

// Anti-aliased coverage of a rounded rectangle at pixel (x, y).
static float RoundCoverage(const RECT& r, float radius, int x, int y) {
    const float hw = (r.right - r.left) / 2.0f, hh = (r.bottom - r.top) / 2.0f;
    const float dx = std::max(std::fabs(x + 0.5f - r.left - hw) - (hw - radius), 0.0f);
    const float dy = std::max(std::fabs(y + 0.5f - r.top - hh) - (hh - radius), 0.0f);
    return std::clamp(radius - std::sqrt(dx * dx + dy * dy) + 0.5f, 0.0f, 1.0f);
}

template <class PixelAt>
static void FillRound(Surface& s, const RECT& r, float radius, float alpha, PixelAt at) {
    for (int y = std::max(0L, r.top); y < std::min<LONG>(s.h, r.bottom); y++)
        for (int x = std::max(0L, r.left); x < std::min<LONG>(s.w, r.right); x++)
            if (float c = RoundCoverage(r, radius, x, y); c > 0) Blend(s.px[y * s.w + x], at(x - r.left, y - r.top), c * alpha);
}

// GDI cannot write alpha, so draw white on black and use the brightness as coverage.
static void Text(Surface& s, Surface& mask, RECT r, HFONT font, const std::wstring& text, UINT align, uint32_t color, float alpha) {
    r = {std::max(0L, r.left), std::max(0L, r.top), std::min<LONG>(s.w, r.right), std::min<LONG>(s.h, r.bottom)};
    FillRect(mask.dc, &r, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
    HGDIOBJ old = SelectObject(mask.dc, font);
    SetTextColor(mask.dc, RGB(255, 255, 255));
    SetBkMode(mask.dc, TRANSPARENT);
    DrawTextW(mask.dc, text.c_str(), static_cast<int>(text.size()), &r, align | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    SelectObject(mask.dc, old);
    GdiFlush();
    for (int y = r.top; y < r.bottom; y++)
        for (int x = r.left; x < r.right; x++)
            if (uint32_t c = mask.px[y * s.w + x] & 255) Blend(s.px[y * s.w + x], color, c / 255.0f * alpha);
}

struct Font {
    HFONT h;
    Font(const wchar_t* face, int px, int weight = FW_NORMAL)
        : h(CreateFontW(-px, 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, face)) {}
    ~Font() { DeleteObject(h); }
    Font(const Font&) = delete;
    Font& operator=(const Font&) = delete;
};

static bool ButtonEnabled(int i) {
    if (g_view == View::Launcher) return i == 0;
    return i == 0 ? g_state.canPrev : i == 1 ? g_state.canToggle : g_state.canNext;
}

static void Draw() {
    if (!g_box || g_layout.w <= 0 || g_layout.h <= 0) return;
    const Layout& l = g_layout;
    auto px = [&](int v) { return MulDiv(v, l.dpi, 96); };
    Surface s(l.w, l.h), mask(l.w, l.h);
    if (!s.px || !mask.px) return;
    // Alpha 1 rather than 0: fully transparent pixels would let clicks fall through.
    std::fill_n(s.px, static_cast<size_t>(l.w) * l.h, 0x01000000u);

    const uint32_t fg = TaskbarIsLight() ? 0xFF000000 : 0xFFFFFFFF;
    const float radius = static_cast<float>(px(4));
    Font icons(L"Segoe Fluent Icons", px(14)), title(L"Segoe UI", px(12), FW_SEMIBOLD), artist(L"Segoe UI", px(12));

    if (g_moveMode) FillRound(s, {0, 0, l.w, l.h}, radius, 0.2f, [&](int, int) { return fg; });

    const int artPx = l.art.right - l.art.left;
    if (g_state.artSize == artPx) {
        FillRound(s, l.art, radius, 1.0f, [&](int x, int y) { return g_state.art[static_cast<size_t>(y) * artPx + x]; });
    } else {
        FillRound(s, l.art, radius, 0.1f, [&](int, int) { return fg; });
        Text(s, mask, l.art, icons.h, L"\xE8D6", DT_CENTER | DT_VCENTER, fg, 0.7f);
    }

    if (g_view != View::Launcher) {
        if (l.text.right <= l.text.left) {
            // no room for text
        } else if (g_state.artist.empty()) {
            Text(s, mask, l.text, title.h, g_state.title, DT_VCENTER, fg, 1.0f);
        } else if (l.h < px(38)) {
            Text(s, mask, l.text, title.h, g_state.title + L" \x2013 " + g_state.artist, DT_VCENTER, fg, 1.0f);
        } else {
            const int mid = l.h / 2, line = px(17);
            Text(s, mask, {l.text.left, mid - line, l.text.right, mid}, title.h, g_state.title, DT_VCENTER, fg, 1.0f);
            Text(s, mask, {l.text.left, mid, l.text.right, mid + line}, artist.h, g_state.artist, DT_VCENTER, fg, 0.7f);
        }

        const wchar_t* glyphs[] = {L"\xE892", g_state.playing ? L"\xE769" : L"\xE768", L"\xE893"};
        for (int i = 0; i < 3; i++) {
            const bool on = ButtonEnabled(i);
            if (on && i == g_hover) FillRound(s, l.btn[i], radius, i == g_pressed ? 0.06f : 0.12f, [&](int, int) { return fg; });
            Text(s, mask, l.btn[i], icons.h, glyphs[i], DT_CENTER | DT_VCENTER, fg, on ? 1.0f : 0.35f);
        }
    } else if (g_hover == 0) {
        FillRound(s, l.art, radius, g_pressed == 0 ? 0.06f : 0.12f, [&](int, int) { return fg; });
    }

    SIZE size{l.w, l.h};
    POINT src{};
    BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    UpdateLayeredWindow(g_box, nullptr, nullptr, &size, s.dc, &src, 0, &bf, ULW_ALPHA);
}

// ---------------------------------------------------------------- widget window

static void UpdateTrayIcon(bool show);

static void Relayout() {
    HWND bar = Taskbar();
    if (!bar || !g_box || g_dragging) return;
    g_layout = ComputeLayout(bar);
    MediaSetArtSize(g_layout.art.right - g_layout.art.left);
    SetWindowPos(g_box, HWND_TOP, g_layout.x, 0, g_layout.w, g_layout.h, SWP_NOACTIVATE);
    Draw();
    // Stay hidden until the icons are known, or if the taskbar is too full; then the tray icon stands in.
    const bool show = g_buttonsKnown && g_layout.fits && g_view != View::Starting;
    ShowWindow(g_box, show ? SW_SHOWNA : SW_HIDE);
    UpdateTrayIcon(g_buttonsKnown && !g_layout.fits);
}

static void LookUpButtons() {
    if (!g_box) return;
    if (g_lookupRunning) { g_lookupAgain = true; return; }
    g_lookupRunning = true;
    FindTaskbarButtons(Taskbar(), g_controller, WM_APP_BUTTONS);
}

// Waits for the taskbar's animation to finish, and turns a burst of changes into one lookup.
static void LookUpButtonsSoon() {
    if (g_box) SetTimer(g_controller, kButtonsTimer, 700, nullptr);
}

static void UpdateTrayIcon(bool show) {
    NOTIFYICONDATAW n{};
    n.cbSize = sizeof n;
    n.hWnd = g_controller;
    n.uID = 1;
    if (show && !g_trayIcon) {
        n.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
        n.uCallbackMessage = WM_APP_TRAY;
        n.hIcon = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), IMAGE_ICON,
                                                GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED));
        wcscpy_s(n.szTip, L"Open Spotify");
        g_trayIcon = Shell_NotifyIconW(NIM_ADD, &n) != FALSE;
    } else if (!show && g_trayIcon) {
        Shell_NotifyIconW(NIM_DELETE, &n);
        g_trayIcon = false;
    }
}

static void CALLBACK OnTaskbarMoved(HWINEVENTHOOK, DWORD, HWND h, LONG object, LONG, DWORD, DWORD) {
    if (object != OBJID_WINDOW || !h || h == g_box || g_layoutPending) return;
    HWND bar = Taskbar();
    if (h != bar && h != FindWindowExW(bar, nullptr, L"TrayNotifyWnd", nullptr)) return;
    g_layoutPending = PostMessageW(g_controller, WM_APP_LAYOUT, 0, 0) != FALSE;
}

static void CreateBox() {
    HWND bar = Taskbar();
    if (!bar) return;  // Explorer is still starting; TaskbarCreated will follow
    g_box = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kBoxClass, L"SongBar", WS_POPUP,
                            0, 0, 1, 1, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!g_box) return;
    SetWindowLongPtrW(g_box, GWL_STYLE, WS_CHILD);
    if (!SetParent(g_box, bar)) { DestroyWindow(g_box); return; }

    if (g_hook) UnhookWinEvent(g_hook);
    DWORD pid = 0, tid = GetWindowThreadProcessId(bar, &pid);
    g_hook = SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE, nullptr, OnTaskbarMoved, pid, tid,
                             WINEVENT_OUTOFCONTEXT);
    RegisterShellHookWindow(g_controller);  // tells us when windows open or close, which moves the icons
    g_buttonsKnown = false;
    Relayout();
    LookUpButtons();
}

// Follows the pointer, but only through places where the widget covers nothing else.
static void DragTo(int wanted) {
    g_wantedX = wanted;
    if (!g_buttonsKnown) return;  // WM_APP_BUTTONS calls this again
    std::vector<Span> spans = FindOtherWidgets(Taskbar());
    spans.insert(spans.end(), g_buttons.begin(), g_buttons.end());
    const int x = NearestFree(std::clamp(wanted, 0, g_layout.maxX), g_layout.w, g_layout.maxX, spans, g_layout.x);
    if (x == g_layout.x) return;
    g_layout.x = x;
    SetWindowPos(g_box, nullptr, x, 0, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

static void DestroyBox() {
    DeregisterShellHookWindow(g_controller);
    KillTimer(g_controller, kButtonsTimer);
    if (g_hook) UnhookWinEvent(g_hook);
    g_hook = nullptr;
    if (g_box) DestroyWindow(g_box);
    g_box = nullptr;
}

static View IdleView() { return GetIdleMode() == IdleMode::Launcher ? View::Launcher : View::Tray; }

static void SetView(View v) {
    g_view = v;
    if (v != View::Song) {
        MediaState empty;
        empty.browsers = std::move(g_state.browsers);
        g_state = std::move(empty);
        g_moveMode = false;
        SetTimer(g_controller, kTrimTimer, 3000, nullptr);  // nothing left to do, so hand memory back once
    }
    g_hover = g_pressed = -1;
    if (v == View::Tray) {
        DestroyBox();
    } else {
        if (g_box) Relayout();
        else CreateBox();
    }
    if (v == View::Tray) UpdateTrayIcon(true);  // keeps the menu reachable while there is no widget
}

static int HitButton(LPARAM l) {
    POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
    for (int i = 0; i < 3; i++)
        if (PtInRect(&g_layout.btn[i], p)) return i;
    return -1;
}

static void SetMoveMode(bool on) {
    g_moveMode = on;
    if (on) LookUpButtons();
    g_hover = g_pressed = -1;
    Draw();
}

static void ShowMenu() {
    HMENU menu = CreatePopupMenu();
    if (g_view != View::Song) {
        AppendMenuW(menu, MF_STRING, kMenuOpen, L"Open Spotify");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    }
    const auto browsers = g_state.browsers;  // the menu runs a message loop, so g_state may change
    for (size_t i = 0; i < browsers.size(); i++) {
        HMENU sub = CreatePopupMenu();
        const UINT base = kMenuBrowsers + static_cast<UINT>(i) * 3;
        AppendMenuW(sub, MF_STRING, base, L"Detect Spotify automatically");
        AppendMenuW(sub, MF_STRING, base + 1, L"Always show");
        AppendMenuW(sub, MF_STRING, base + 2, L"Ignore");
        CheckMenuRadioItem(sub, base, base + 2, base + static_cast<UINT>(GetBrowserRule(browsers[i])), MF_BYCOMMAND);
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(sub), browsers[i].c_str());
    }
    if (!browsers.empty()) AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    HMENU pos = CreatePopupMenu();
    AppendMenuW(pos, MF_STRING, kMenuLeft, L"Left end");
    AppendMenuW(pos, MF_STRING, kMenuTray, L"Beside the system tray");
    AppendMenuW(pos, MF_STRING | (g_view == View::Song ? 0 : MF_GRAYED), kMenuDrag, g_moveMode ? L"Cancel dragging" : L"Drag to move");
    CheckMenuRadioItem(pos, kMenuLeft, kMenuDrag, kMenuLeft + static_cast<UINT>(GetPosition()), MF_BYCOMMAND);
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(pos), L"Position");
    HMENU idle = CreatePopupMenu();
    AppendMenuW(idle, MF_STRING, kMenuIdleTray, L"Tray icon only");
    AppendMenuW(idle, MF_STRING, kMenuIdleLauncher, L"Button on the taskbar");
    CheckMenuRadioItem(idle, kMenuIdleTray, kMenuIdleLauncher, kMenuIdleTray + static_cast<UINT>(GetIdleMode()), MF_BYCOMMAND);
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(idle), L"When Spotify is closed");
    const bool startup = GetStartWithWindows();
    AppendMenuW(menu, MF_STRING | (startup ? MF_CHECKED : 0), kMenuStartup, L"Start with Windows");
    AppendMenuW(menu, MF_STRING, kMenuExit, L"Exit");

    POINT p{};
    GetCursorPos(&p);
    SetForegroundWindow(g_controller);  // otherwise the menu would not close on an outside click
    const UINT id = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_BOTTOMALIGN | TPM_RIGHTBUTTON, p.x, p.y, 0,
                                   g_controller, nullptr);
    PostMessageW(g_controller, WM_NULL, 0, 0);
    DestroyMenu(menu);

    if (id && id < kMenuBrowsers) {
        PostMessageW(g_controller, WM_COMMAND, id, 0);
    } else if (id) {
        SetBrowserRule(browsers[(id - kMenuBrowsers) / 3], static_cast<BrowserRule>((id - kMenuBrowsers) % 3));
        MediaRefresh();
    }
}

static LRESULT CALLBACK BoxProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_SETCURSOR:
        if (!g_moveMode) break;
        SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
        return TRUE;
    case WM_MOUSEMOVE:
        if (g_dragging) {
            DragTo(g_layout.x + GET_X_LPARAM(l) - g_grabX);
            return 0;
        }
        if (g_moveMode) return 0;
        if (int i = HitButton(l); i != g_hover) { g_hover = i; Draw(); }
        {
            TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, h, 0};
            TrackMouseEvent(&t);
        }
        return 0;
    case WM_CAPTURECHANGED:  // drag interrupted before the button was released
        if (g_dragging) { g_dragging = false; SetMoveMode(false); Relayout(); }
        return 0;
    case WM_MOUSELEAVE: g_hover = g_pressed = -1; Draw(); return 0;
    case WM_LBUTTONDOWN:
        if (g_moveMode) {
            g_dragging = true;
            g_grabX = GET_X_LPARAM(l);
            g_wantedX = g_layout.x;
            LookUpButtons();  // icons may have changed since
            SetCapture(h);
            return 0;
        }
        g_pressed = HitButton(l);
        Draw();
        return 0;
    case WM_LBUTTONUP: {
        if (g_dragging) {
            g_dragging = false;
            ReleaseCapture();
            SetCustomX(MulDiv(g_layout.x, 96, g_layout.dpi));
            SetMoveMode(false);
            Relayout();
            return 0;
        }
        const int i = HitButton(l), was = g_pressed;
        g_pressed = -1;
        if (i >= 0 && i == was && ButtonEnabled(i)) {
            if (g_view == View::Launcher) OpenSpotify();
            else MediaSend(static_cast<Command>(i));
        }
        Draw();
        return 0;
    }
    case WM_RBUTTONUP: PostMessageW(g_controller, WM_APP_TRAY, 0, WM_RBUTTONUP); return 0;
    case WM_DPICHANGED_AFTERPARENT: PostMessageW(g_controller, WM_APP_LAYOUT, 0, 0); return 0;
    case WM_NCDESTROY:
        if (h == g_box) { g_box = nullptr; g_moveMode = g_dragging = false; }
        break;
    }
    return DefWindowProcW(h, m, w, l);
}

static LRESULT CALLBACK ControllerProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (g_taskbarCreated && m == g_taskbarCreated) {  // Explorer restarted and took the widget with it
        DestroyBox();
        g_trayIcon = false;
        if (g_view != View::Starting) SetView(g_view);
        return 0;
    }
    if (g_shellHook && m == g_shellHook) {
        if (w == HSHELL_WINDOWCREATED || w == HSHELL_WINDOWDESTROYED) LookUpButtonsSoon();
        return 0;
    }
    switch (m) {
    case WM_APP_MEDIA: {
        std::unique_ptr<MediaState> s(reinterpret_cast<MediaState*>(l));
        if (s->active && s->title != g_state.title) LookUpButtonsSoon();  // also catches newly pinned apps
        if (s->active) {
            KillTimer(h, kHideTimer);
            g_state = std::move(*s);
            if (g_view != View::Song) SetView(View::Song);
            else Relayout();  // also moves clear of widgets that appeared since the last update
        } else {
            g_state.browsers = s->browsers;
            // Sessions drop out briefly between songs; wait before hiding.
            if (g_view == View::Song) SetTimer(h, kHideTimer, 1500, nullptr);
            else if (g_view == View::Starting) SetView(IdleView());
        }
        return 0;
    }
    case WM_TIMER:
        KillTimer(h, w);
        if (w == kHideTimer) SetView(IdleView());
        if (w == kButtonsTimer) LookUpButtons();
        // Once after startup and once after Spotify closes: hand back pages no longer needed.
        if (w == kTrimTimer) SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
        return 0;
    case WM_APP_TRAY:
        if (LOWORD(l) == WM_RBUTTONUP) ShowMenu();
        if (LOWORD(l) == WM_LBUTTONUP) OpenSpotify();
        return 0;
    case WM_APP_BUTTONS: {
        std::unique_ptr<std::vector<Span>> spans(reinterpret_cast<std::vector<Span>*>(l));
        g_lookupRunning = false;
        if (!spans->empty()) g_buttons = std::move(*spans);  // on failure keep the last known icons
        g_buttonsKnown = true;
        if (std::exchange(g_lookupAgain, false)) LookUpButtons();
        if (g_dragging) DragTo(g_wantedX);
        else Relayout();
        return 0;
    }
    case WM_COMMAND:
        switch (LOWORD(w)) {
        case kMenuStartup: SetStartWithWindows(!GetStartWithWindows()); break;
        case kMenuExit: DestroyWindow(h); break;
        case kMenuLeft:
        case kMenuTray:
            SetPosition(LOWORD(w) == kMenuLeft ? Position::Left : Position::Tray);
            SetMoveMode(false);
            Relayout();
            break;
        case kMenuDrag:
            if (g_view == View::Song) SetMoveMode(!g_moveMode);
            break;
        case kMenuIdleTray:
        case kMenuIdleLauncher:
            SetIdleMode(LOWORD(w) == kMenuIdleLauncher ? IdleMode::Launcher : IdleMode::Tray);
            if (g_view == View::Launcher || g_view == View::Tray) SetView(IdleView());
            break;
        case kMenuOpen: OpenSpotify(); break;
        }
        return 0;
    case WM_APP_LAYOUT: g_layoutPending = false; Relayout(); LookUpButtonsSoon(); return 0;
    case WM_SETTINGCHANGE:  // theme or taskbar settings
    case WM_DISPLAYCHANGE: Relayout(); LookUpButtonsSoon(); return 0;
    case WM_POWERBROADCAST:
        if (w == PBT_APMRESUMEAUTOMATIC) MediaRefresh();
        return TRUE;
    case WM_DESTROY:
        UpdateTrayIcon(false);
        DestroyBox();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    HANDLE once = CreateMutexW(nullptr, FALSE, L"Local\\SongBarSingleInstance");
    if (!once || GetLastError() == ERROR_ALREADY_EXISTS) return 0;

    ImmDisableIME(static_cast<DWORD>(-1));  // no typing here, so skip loading the text-input stack

    WNDCLASSW c{};
    c.hInstance = inst;
    c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    c.lpfnWndProc = BoxProc;
    c.lpszClassName = kBoxClass;
    RegisterClassW(&c);
    c.lpfnWndProc = ControllerProc;
    c.lpszClassName = kControllerClass;
    RegisterClassW(&c);

    g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    g_shellHook = RegisterWindowMessageW(L"SHELLHOOK");
    g_controller = CreateWindowExW(WS_EX_TOOLWINDOW, kControllerClass, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, inst, nullptr);
    if (!g_controller) return 1;
    // The first media update decides what to show.
    MediaStart(g_controller, WM_APP_MEDIA);
    SetTimer(g_controller, kTrimTimer, 5000, nullptr);

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    MediaStop();
    return 0;
}
