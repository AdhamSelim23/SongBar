// Lists Windows media sessions and shows which one we would treat as Spotify.
//   media_test                 list once
//   media_test watch [secs]    relist on every change event
//   media_test next|prev|toggle   send a command to the chosen session
#include <windows.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Media.h>
#include <winrt/Windows.Media.Control.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

using namespace winrt;
using namespace winrt::Windows::Media::Control;
using Session = GlobalSystemMediaTransportControlsSession;
using Manager = GlobalSystemMediaTransportControlsSessionManager;
using Status = GlobalSystemMediaTransportControlsSessionPlaybackStatus;

enum class Kind { Other, Browser, SpotifyWeb, SpotifyDesktop };
static const char* const kKindNames[] = {
    "other app", "browser, not Spotify", "browser, looks like Spotify", "Spotify desktop"};

struct Track {
    hstring title, artist, album;
    bool playing = false, canNext = false, canPrev = false;
};

static Kind Classify(const Session& s, const Track& t) {
    std::wstring id{s.SourceAppUserModelId()};
    std::transform(id.begin(), id.end(), id.begin(), towlower);
    auto has = [&](std::wstring_view v) { return id.find(v) != std::wstring::npos; };

    if (has(L"spotify")) return Kind::SpotifyDesktop;
    // 308046b0af4a39cb is Firefox's default-install id.
    for (auto b : {L"chrome", L"msedge", L"firefox", L"308046b0af4a39cb", L"brave", L"opera", L"vivaldi"})
        if (has(b)) {
            bool match = !t.title.empty() && !t.artist.empty() && !t.album.empty() && t.canNext;
            return match ? Kind::SpotifyWeb : Kind::Browser;
        }
    return Kind::Other;
}

static Track ReadTrack(const Session& s) {
    Track t;
    if (auto info = s.GetPlaybackInfo()) {
        t.playing = info.PlaybackStatus() == Status::Playing;
        t.canNext = info.Controls().IsNextEnabled();
        t.canPrev = info.Controls().IsPreviousEnabled();
    }
    try {
        if (auto p = s.TryGetMediaPropertiesAsync().get()) {
            t.title = p.Title();
            t.artist = p.Artist();
            t.album = p.AlbumTitle();
        }
    } catch (const hresult_error&) {}  // the session can close while we read it
    return t;
}

// Playing beats paused; at equal state, desktop beats web.
static Session Pick(const Manager& mgr, bool print) {
    Session best{nullptr};
    int bestScore = 0;
    for (const Session& s : mgr.GetSessions()) {
        Track t = ReadTrack(s);
        Kind k = Classify(s, t);
        if (print)
            printf("  [%s] %s\n    %s  next=%d prev=%d\n    title=\"%s\" artist=\"%s\" album=\"%s\"\n",
                   kKindNames[static_cast<int>(k)], to_string(s.SourceAppUserModelId()).c_str(),
                   t.playing ? "playing" : "not playing", t.canNext, t.canPrev,
                   to_string(t.title).c_str(), to_string(t.artist).c_str(), to_string(t.album).c_str());
        if (k < Kind::SpotifyWeb) continue;
        int score = (t.playing ? 2 : 0) + (k == Kind::SpotifyDesktop ? 2 : 1);
        if (score > bestScore) { bestScore = score; best = s; }
    }
    if (print) {
        printf("  => chosen: %s\n", best ? to_string(best.SourceAppUserModelId()).c_str() : "none");
        fflush(stdout);
    }
    return best;
}

static void Watch(const Manager& mgr, int seconds) {
    handle changed{CreateEventW(nullptr, FALSE, FALSE, nullptr)};
    HANDLE h = changed.get();
    auto signal = [h](auto&&, auto&&) { SetEvent(h); };
    struct Hook {
        Session::MediaPropertiesChanged_revoker media;
        Session::PlaybackInfoChanged_revoker playback;
    };
    std::vector<Hook> hooks;
    auto root = mgr.SessionsChanged(auto_revoke, signal);
    const ULONGLONG start = GetTickCount64(), end = start + seconds * 1000ULL;
    for (;;) {
        hooks.clear();
        for (const Session& s : mgr.GetSessions())
            hooks.push_back({s.MediaPropertiesChanged(auto_revoke, signal),
                             s.PlaybackInfoChanged(auto_revoke, signal)});
        printf("[%6llu ms]\n", GetTickCount64() - start);
        Pick(mgr, true);
        ULONGLONG now = GetTickCount64();
        if (now >= end || WaitForSingleObject(h, static_cast<DWORD>(end - now)) != WAIT_OBJECT_0) return;
        Sleep(100);  // one track change raises several events
    }
}

int main(int argc, char** argv) try {
    SetConsoleOutputCP(CP_UTF8);
    init_apartment();
    Manager mgr = Manager::RequestAsync().get();
    std::string_view cmd = argc > 1 ? argv[1] : "list";

    if (cmd == "list") { Pick(mgr, true); return 0; }
    if (cmd == "watch") { Watch(mgr, argc > 2 ? atoi(argv[2]) : 60); return 0; }

    Session s = Pick(mgr, false);
    if (!s) { puts("no Spotify session"); return 1; }
    bool ok = false;
    if (cmd == "next") ok = s.TrySkipNextAsync().get();
    else if (cmd == "prev") ok = s.TrySkipPreviousAsync().get();
    else if (cmd == "toggle") ok = s.TryTogglePlayPauseAsync().get();
    else { puts("usage: media_test [list | watch [secs] | next | prev | toggle]"); return 2; }
    printf("%s -> %s\n", argv[1], ok ? "accepted" : "rejected");
    return ok ? 0 : 1;
} catch (const hresult_error& e) {
    printf("error 0x%08X: %s\n", static_cast<unsigned>(e.code()), to_string(e.message()).c_str());
    return 1;
}
