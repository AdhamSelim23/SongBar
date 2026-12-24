#pragma once
#include <string>

enum class BrowserRule { Auto = 0, Always = 1, Ignore = 2 };

BrowserRule GetBrowserRule(const std::wstring& browser);
void SetBrowserRule(const std::wstring& browser, BrowserRule rule);

enum class Position { Left = 0, Tray = 1, Custom = 2 };

Position GetPosition();
int GetCustomX();  // distance from the taskbar's left end, in 96-dpi units
void SetPosition(Position p);
void SetCustomX(int x);  // also switches to Position::Custom

// What to show while Spotify is closed.
enum class IdleMode { Tray = 0, Launcher = 1 };

IdleMode GetIdleMode();
void SetIdleMode(IdleMode m);

bool GetStartWithWindows();
void SetStartWithWindows(bool on);

bool TaskbarIsLight();
// True when the left end of the taskbar holds neither Start nor the Widgets button.
bool TaskbarLeftIsFree();
