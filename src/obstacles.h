#pragma once
#include <windows.h>
#include <vector>

struct Span { int left, right; };  // relative to the taskbar's left end

// Widgets that other apps have attached to the taskbar.
std::vector<Span> FindOtherWidgets(HWND bar);

// Looks up Start, search, app and tray buttons on a short-lived thread, then posts `msg` to
// `target` with a std::vector<Span>* in lParam, owned by the receiver. Posts nothing on failure.
void FindTaskbarButtons(HWND bar, HWND target, UINT msg);

// Closest x to `wanted` in 0..maxX where `width` touches no span, or `fallback` if nothing fits.
int NearestFree(int wanted, int width, int maxX, const std::vector<Span>& spans, int fallback);
