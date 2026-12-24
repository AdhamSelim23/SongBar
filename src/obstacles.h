#pragma once
#include <windows.h>
#include "placement.h"

// Widgets that other apps have attached to the taskbar.
std::vector<Span> FindOtherWidgets(HWND bar);

// Looks up Start, search, app and tray buttons on a short-lived thread, then posts `msg` to
// `target` with a std::vector<Span>* in lParam, owned by the receiver; empty on failure.
void FindTaskbarButtons(HWND bar, HWND target, UINT msg);
