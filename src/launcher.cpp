#include "launcher.h"
#include <windows.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <thread>

void OpenSpotify() {
    // Off the UI thread: launching can be slow, and the widget shares input with the taskbar.
    std::thread([] {
        const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE));
        wchar_t id[256];
        DWORD size = 256;
        const bool installed = SUCCEEDED(AssocQueryStringW(ASSOCF_IS_PROTOCOL, ASSOCSTR_PROGID, L"spotify", nullptr, id, &size));
        ShellExecuteW(nullptr, L"open", installed ? L"spotify:" : L"https://open.spotify.com/", nullptr, nullptr, SW_SHOWNORMAL);
        if (com) CoUninitialize();
    }).detach();
}
