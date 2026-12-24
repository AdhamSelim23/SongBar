#include "obstacles.h"
#include <unknwn.h>
#include <uiautomation.h>
#include <winrt/base.h>
#include <cstdlib>
#include <memory>
#include <thread>

std::vector<Span> FindOtherWidgets(HWND bar) {
    std::vector<Span> out;
    DWORD explorer = 0;
    GetWindowThreadProcessId(bar, &explorer);
    for (HWND c = GetWindow(bar, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT)) {
        DWORD pid = 0;
        GetWindowThreadProcessId(c, &pid);
        RECT r{};
        if (pid == explorer || pid == GetCurrentProcessId() || !IsWindowVisible(c) || !GetWindowRect(c, &r)) continue;
        MapWindowPoints(nullptr, bar, reinterpret_cast<POINT*>(&r), 2);
        if (r.right > r.left) out.push_back({r.left, r.right});
    }
    return out;
}

static std::vector<Span> ReadButtons(HWND bar) {
    using winrt::check_hresult;
    auto uia = winrt::create_instance<IUIAutomation>(__uuidof(CUIAutomation));
    winrt::com_ptr<IUIAutomationElement> root;
    check_hresult(uia->ElementFromHandle(bar, root.put()));
    VARIANT type{};
    type.vt = VT_I4;
    type.lVal = UIA_ButtonControlTypeId;
    winrt::com_ptr<IUIAutomationCondition> isButton;
    check_hresult(uia->CreatePropertyCondition(UIA_ControlTypePropertyId, type, isButton.put()));
    winrt::com_ptr<IUIAutomationCacheRequest> cache;
    check_hresult(uia->CreateCacheRequest(cache.put()));
    check_hresult(cache->AddProperty(UIA_BoundingRectanglePropertyId));
    winrt::com_ptr<IUIAutomationElementArray> found;
    check_hresult(root->FindAllBuildCache(TreeScope_Descendants, isButton.get(), cache.get(), found.put()));
    int count = 0;
    if (found) check_hresult(found->get_Length(&count));

    RECT origin{};
    GetWindowRect(bar, &origin);
    std::vector<Span> out;
    for (int i = 0; i < count; i++) {
        winrt::com_ptr<IUIAutomationElement> e;
        RECT r{};
        if (FAILED(found->GetElement(i, e.put())) || FAILED(e->get_CachedBoundingRectangle(&r))) continue;
        if (r.right > r.left) out.push_back({r.left - origin.left, r.right - origin.left});
    }
    return out;
}

void FindTaskbarButtons(HWND bar, HWND target, UINT msg) {
    // Off the UI thread: the widget shares input with the taskbar, so waiting on it there could freeze both.
    std::thread([=] {
        try {
            winrt::init_apartment();
            auto spans = std::make_unique<std::vector<Span>>(ReadButtons(bar));
            if (!spans->empty() && PostMessageW(target, msg, 0, reinterpret_cast<LPARAM>(spans.get()))) spans.release();
        } catch (const winrt::hresult_error&) {}
    }).detach();
}

int NearestFree(int wanted, int width, int maxX, const std::vector<Span>& spans, int fallback) {
    int best = fallback, bestDistance = -1;
    auto consider = [&](int x) {
        if (x < 0 || x > maxX) return;
        for (const Span& s : spans)
            if (x < s.right && x + width > s.left) return;
        const int distance = std::abs(x - wanted);
        if (bestDistance < 0 || distance < bestDistance) { best = x; bestDistance = distance; }
    };
    consider(wanted);
    consider(0);
    consider(maxX);
    for (const Span& s : spans) { consider(s.right); consider(s.left - width); }
    return best;
}
