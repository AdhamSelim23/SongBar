#include "media.h"
#include "settings.h"
#include <unknwn.h>
#include <shcore.h>
#include <wincodec.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Storage.Streams.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <mutex>
#include <string_view>
#include <thread>

using namespace winrt;
using namespace winrt::Windows::Media::Control;
using Session = GlobalSystemMediaTransportControlsSession;
using Manager = GlobalSystemMediaTransportControlsSessionManager;
using Props = GlobalSystemMediaTransportControlsSessionMediaProperties;
using Status = GlobalSystemMediaTransportControlsSessionPlaybackStatus;

static HWND g_target;
static UINT g_msg;
static HANDLE g_wake;
static std::thread g_thread;
static std::atomic<bool> g_quit, g_sessionsDirty, g_mediaDirty;
static std::atomic<int> g_artSize{32};
static std::mutex g_queueLock;
static std::vector<Command> g_queue;

template <class Op>
static auto Await(Op op) {
    if (op.wait_for(std::chrono::seconds(5)) != winrt::Windows::Foundation::AsyncStatus::Completed) {
        op.Cancel();
        throw hresult_error(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
    }
    return op.GetResults();
}

static std::wstring Lower(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), towlower);
    return s;
}

static const wchar_t* BrowserName(const std::wstring& id) {
    static constexpr struct { std::wstring_view match; const wchar_t* name; } kBrowsers[] = {
        {L"msedge", L"Edge"}, {L"chrome", L"Chrome"}, {L"firefox", L"Firefox"},
        {L"308046b0af4a39cb", L"Firefox"},  // Firefox's default-install id
        {L"brave", L"Brave"}, {L"opera", L"Opera"}, {L"vivaldi", L"Vivaldi"}};
    for (auto& b : kBrowsers)
        if (id.find(b.match) != std::wstring::npos) return b.name;
    return nullptr;
}

static bool LooksLikeSpotifyWeb(const wchar_t* browser, const Props& p, bool canNext) {
    switch (GetBrowserRule(browser)) {
    case BrowserRule::Always: return true;
    case BrowserRule::Ignore: return false;
    default: return canNext && !p.Title().empty() && !p.Artist().empty() && !p.AlbumTitle().empty();
    }
}

// Centre-crops to a square and scales to size x size.
static std::vector<uint32_t> DecodeArt(const Props& p, int size) {
    auto ref = p.Thumbnail();
    if (!ref) return {};
    auto stream = Await(ref.OpenReadAsync());
    com_ptr<IStream> in;
    check_hresult(CreateStreamOverRandomAccessStream(winrt::get_unknown(stream), IID_PPV_ARGS(in.put())));
    auto wic = create_instance<IWICImagingFactory>(CLSID_WICImagingFactory);
    com_ptr<IWICBitmapDecoder> dec;
    check_hresult(wic->CreateDecoderFromStream(in.get(), nullptr, WICDecodeMetadataCacheOnDemand, dec.put()));
    com_ptr<IWICBitmapFrameDecode> frame;
    check_hresult(dec->GetFrame(0, frame.put()));
    com_ptr<IWICFormatConverter> conv;
    check_hresult(wic->CreateFormatConverter(conv.put()));
    check_hresult(conv->Initialize(frame.get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0,
                                   WICBitmapPaletteTypeCustom));
    UINT w = 0, h = 0;
    check_hresult(conv->GetSize(&w, &h));
    const UINT side = std::min(w, h);
    WICRect crop{static_cast<INT>((w - side) / 2), static_cast<INT>((h - side) / 2), static_cast<INT>(side),
                 static_cast<INT>(side)};
    com_ptr<IWICBitmapClipper> clip;
    check_hresult(wic->CreateBitmapClipper(clip.put()));
    check_hresult(clip->Initialize(conv.get(), &crop));
    com_ptr<IWICBitmapScaler> scale;
    check_hresult(wic->CreateBitmapScaler(scale.put()));
    check_hresult(scale->Initialize(clip.get(), size, size, WICBitmapInterpolationModeFant));
    std::vector<uint32_t> px(static_cast<size_t>(size) * size);
    check_hresult(scale->CopyPixels(nullptr, size * 4, size * size * 4, reinterpret_cast<BYTE*>(px.data())));
    return px;
}

// Returns freed heap pages to Windows after decoding a cover.
static void TrimHeap() {
    HEAP_OPTIMIZE_RESOURCES_INFORMATION info{HEAP_OPTIMIZE_RESOURCES_CURRENT_VERSION, 0};
    HeapSetInformation(nullptr, HeapOptimizeResources, &info, sizeof info);
}

static void Publish(const MediaState& s) {
    auto* copy = new MediaState(s);
    if (!PostMessageW(g_target, g_msg, 0, reinterpret_cast<LPARAM>(copy))) delete copy;
}

struct Watched {
    Session session;
    Session::MediaPropertiesChanged_revoker media;
    Session::PlaybackInfoChanged_revoker playback;
};

static std::vector<Watched> WatchSessions(const Manager& mgr) {
    std::vector<Watched> out;
    for (const Session& s : mgr.GetSessions()) {
        try {
            // Only listen to apps that could be Spotify, so other media never wakes the widget.
            const std::wstring id = Lower(std::wstring{s.SourceAppUserModelId()});
            const wchar_t* browser = BrowserName(id);
            const bool desktop = id.find(L"spotify") != std::wstring::npos;
            if (!desktop && (!browser || GetBrowserRule(browser) == BrowserRule::Ignore)) {
                out.push_back({s, {}, {}});  // still listed, so the menu can offer it
                continue;
            }
            out.push_back({s,
                           s.MediaPropertiesChanged(auto_revoke, [](auto&&, auto&&) { g_mediaDirty = true; SetEvent(g_wake); }),
                           s.PlaybackInfoChanged(auto_revoke, [](auto&&, auto&&) { SetEvent(g_wake); })});
        } catch (const hresult_error&) {}  // closed meanwhile; SessionsChanged will follow
    }
    return out;
}

static void Execute(const Session& s, Command c) {
    try {
        switch (c) {
        case Command::Prev: Await(s.TrySkipPreviousAsync()); break;
        case Command::Toggle: Await(s.TryTogglePlayPauseAsync()); break;
        case Command::Next: Await(s.TrySkipNextAsync()); break;
        }
    } catch (const hresult_error&) {}
}

static void RunSession() {
    Manager mgr = Await(Manager::RequestAsync());
    auto hook = mgr.SessionsChanged(auto_revoke, [](auto&&, auto&&) { g_sessionsDirty = true; SetEvent(g_wake); });
    std::vector<Watched> watched;
    Session current{nullptr};
    MediaState state;
    std::wstring artKey;
    g_sessionsDirty = true;
    bool first = true;

    while (!g_quit) {
        std::vector<Command> commands;
        {
            std::lock_guard lock(g_queueLock);
            commands.swap(g_queue);
        }
        if (current)
            for (Command c : commands) Execute(current, c);
        if (g_sessionsDirty.exchange(false)) watched = WatchSessions(mgr);
        const bool mediaDirty = g_mediaDirty.exchange(false);

        // Playing beats paused; at equal state, desktop beats web.
        MediaState next;
        Session best{nullptr};
        Props bestProps{nullptr};
        std::wstring bestId;
        int bestScore = 0;
        for (auto& w : watched) {
            try {
                std::wstring id = Lower(std::wstring{w.session.SourceAppUserModelId()});
                const bool desktop = id.find(L"spotify") != std::wstring::npos;
                const wchar_t* browser = desktop ? nullptr : BrowserName(id);
                if (!desktop && !browser) continue;
                if (browser && std::find(next.browsers.begin(), next.browsers.end(), browser) == next.browsers.end())
                    next.browsers.push_back(browser);
                if (browser && GetBrowserRule(browser) == BrowserRule::Ignore) continue;
                auto info = w.session.GetPlaybackInfo();
                auto props = Await(w.session.TryGetMediaPropertiesAsync());
                if (!info || !props || props.Title().empty()) continue;
                auto controls = info.Controls();
                if (browser && !LooksLikeSpotifyWeb(browser, props, controls.IsNextEnabled())) continue;
                const bool playing = info.PlaybackStatus() == Status::Playing;
                const int score = (playing ? 2 : 0) + (desktop ? 2 : 1);
                if (score <= bestScore) continue;
                bestScore = score;
                best = w.session;
                bestProps = props;
                bestId = id;
                next.active = true;
                next.playing = playing;
                next.canPrev = controls.IsPreviousEnabled();
                next.canNext = controls.IsNextEnabled();
                next.canToggle = controls.IsPlayPauseToggleEnabled() || controls.IsPlayEnabled() || controls.IsPauseEnabled();
                next.title = props.Title();
                next.artist = props.Artist();
            } catch (const hresult_error&) {}  // one broken session must not hide the others
        }
        current = best;

        if (best) {
            // Art can arrive after the title, so also reload it on any media change.
            std::wstring key = bestId + L'\n' + next.title + L'\n' + next.artist;
            if (mediaDirty || key != artKey) {
                try {
                    const int size = g_artSize;
                    next.art = DecodeArt(bestProps, size);
                    next.artSize = next.art.empty() ? 0 : size;
                } catch (const hresult_error&) { next.art.clear(); next.artSize = 0; }
                artKey = key;
                TrimHeap();
            } else {
                next.art = std::move(state.art);
                next.artSize = state.artSize;
            }
        } else {
            artKey.clear();
        }
        const bool changed = first || next.active || state.active || next.browsers != state.browsers;
        first = false;
        state = std::move(next);
        if (changed) Publish(state);
        WaitForSingleObject(g_wake, INFINITE);
    }
}

static void ThreadMain() {
    init_apartment();
    while (!g_quit) {
        try {
            RunSession();
        } catch (const hresult_error&) {
            Publish({});
        }
        if (!g_quit) WaitForSingleObject(g_wake, 3000);  // media service unavailable, retry
    }
}

void MediaStart(HWND target, UINT msg) {
    g_target = target;
    g_msg = msg;
    g_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_thread = std::thread(ThreadMain);
}

void MediaStop() {
    g_quit = true;
    SetEvent(g_wake);
    if (g_thread.joinable()) g_thread.join();
}

void MediaSend(Command c) {
    {
        std::lock_guard lock(g_queueLock);
        g_queue.push_back(c);
    }
    SetEvent(g_wake);
}

void MediaRefresh() {
    g_sessionsDirty = true;
    g_mediaDirty = true;
    SetEvent(g_wake);
}

void MediaSetArtSize(int px) {
    if (g_artSize.exchange(px) != px) MediaRefresh();
}
