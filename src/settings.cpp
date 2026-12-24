#include "settings.h"
#include <windows.h>

static const wchar_t kApp[] = L"Software\\SongBar";
static const wchar_t kRules[] = L"Software\\SongBar\\Browsers";
static const wchar_t kRun[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static const wchar_t kExplorer[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced";
static const wchar_t kTheme[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";
static const wchar_t kAppName[] = L"SongBar";

static DWORD ReadDword(const wchar_t* key, const wchar_t* name, DWORD fallback) {
    DWORD v = 0, size = sizeof v;
    return RegGetValueW(HKEY_CURRENT_USER, key, name, RRF_RT_REG_DWORD, nullptr, &v, &size) == ERROR_SUCCESS ? v : fallback;
}

BrowserRule GetBrowserRule(const std::wstring& browser) {
    DWORD v = ReadDword(kRules, browser.c_str(), 0);
    return v <= 2 ? static_cast<BrowserRule>(v) : BrowserRule::Auto;
}

void SetBrowserRule(const std::wstring& browser, BrowserRule rule) {
    DWORD v = static_cast<DWORD>(rule);
    RegSetKeyValueW(HKEY_CURRENT_USER, kRules, browser.c_str(), REG_DWORD, &v, sizeof v);
}

static void WriteDword(const wchar_t* name, DWORD v) {
    RegSetKeyValueW(HKEY_CURRENT_USER, kApp, name, REG_DWORD, &v, sizeof v);
}

Position GetPosition() {
    DWORD v = ReadDword(kApp, L"Position", 0);
    return v <= 2 ? static_cast<Position>(v) : Position::Left;
}

int GetCustomX() { return static_cast<int>(ReadDword(kApp, L"PositionX", 0) & 0xFFFF); }

void SetPosition(Position p) { WriteDword(L"Position", static_cast<DWORD>(p)); }

void SetCustomX(int x) {
    WriteDword(L"PositionX", static_cast<DWORD>(x < 0 ? 0 : x));
    SetPosition(Position::Custom);
}

IdleMode GetIdleMode() { return ReadDword(kApp, L"WhenClosed", 0) == 1 ? IdleMode::Launcher : IdleMode::Tray; }

void SetIdleMode(IdleMode m) { WriteDword(L"WhenClosed", static_cast<DWORD>(m)); }

static std::wstring RunCommand() {
    std::wstring path(32768, L'\0');
    path.resize(GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size())));
    return L"\"" + path + L"\"";
}

bool GetStartWithWindows() {
    wchar_t buf[2048];
    DWORD size = sizeof buf;
    return RegGetValueW(HKEY_CURRENT_USER, kRun, kAppName, RRF_RT_REG_SZ, nullptr, buf, &size) == ERROR_SUCCESS &&
           RunCommand() == buf;
}

void SetStartWithWindows(bool on) {
    if (on) {
        std::wstring cmd = RunCommand();
        RegSetKeyValueW(HKEY_CURRENT_USER, kRun, kAppName, REG_SZ, cmd.c_str(),
                        static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteKeyValueW(HKEY_CURRENT_USER, kRun, kAppName);
    }
}

bool TaskbarIsLight() { return ReadDword(kTheme, L"SystemUsesLightTheme", 0) != 0; }

bool TaskbarLeftIsFree() {
    return ReadDword(kExplorer, L"TaskbarAl", 1) == 1 && ReadDword(kExplorer, L"TaskbarDa", 1) == 0;
}
