#pragma once
#include <windows.h>
#include <cstdint>
#include <string>
#include <vector>

struct MediaState {
    bool active = false;  // a Spotify session exists
    bool playing = false, canPrev = false, canToggle = false, canNext = false;
    std::wstring title, artist;
    int artSize = 0;  // art is artSize x artSize premultiplied BGRA; 0 = none
    std::vector<uint32_t> art;
    std::vector<std::wstring> browsers;  // browsers that currently have a media session
};

enum class Command { Prev, Toggle, Next };

// All media work happens on one background thread so the taskbar never waits on it.
// Each update is posted as `msg` with a MediaState* in lParam, owned by the receiver.
void MediaStart(HWND target, UINT msg);
void MediaStop();
void MediaSend(Command c);
void MediaRefresh();
void MediaSetArtSize(int px);
