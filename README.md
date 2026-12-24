# SongBar

A lightweight Windows 11 taskbar widget for Spotify. It shows the current song on your taskbar, with album art and back, play/pause and skip buttons.

It works with the Spotify desktop app and with Spotify Web in your browser. You don't need to sign in, set up an API key or install a browser extension.

## Features

- Song title, artist and album art, updated as the song changes
- Back, play/pause and skip buttons
- Sits at the left end of the taskbar, beside the system tray, or anywhere free that you drag it to
- When Spotify is closed, shrinks to a small button or a tray icon that opens Spotify
- Follows the light or dark taskbar theme
- Can start with Windows

It is a single small exe with no installer. It waits for Windows to report changes instead of checking on a timer, so it uses almost no CPU, and it typically holds about 2 MB of its own memory.

## Install

Download `SongBar.exe` from the Releases page, put it in a folder where it can stay, and run it.

The exe is not signed, so Windows SmartScreen may show a warning the first time you open it. If you would rather not run a downloaded exe, you can build it yourself.

To uninstall, turn off **Start with Windows** in the menu, choose **Exit**, and delete the exe. Settings are stored in the registry under `HKEY_CURRENT_USER\Software\SongBar`, which you can also delete.

## Use

Right-click the widget, or its tray icon, for the menu:

| Menu item | What it does |
|---|---|
| **Position** | Left end, beside the system tray, or **Drag to move** |
| **When Spotify is closed** | Show only a tray icon, or a button on the taskbar |
| **Browser name** (while it has media open) | Detect Spotify automatically, always show that browser's media, or ignore it |
| **Start with Windows** | Open SongBar when you sign in |
| **Exit** | Close SongBar |

## Known limits

- **Spotify Web is detected by a best guess.** Windows reports which browser is playing, but not which site. SongBar looks for a title, artist, album and a working skip button. Other music sites, such as YouTube Music, can look the same. If that happens, set the browser to **Ignore**; this also hides Spotify Web in that browser.
- **Another tab can hide Spotify Web.** A browser normally tells Windows about only one tab's media at a time. If a video or stream takes over in another tab, SongBar can't see Spotify, and **Always show** displays the other tab instead. Pausing and replaying Spotify may bring it back. To avoid this, use the Spotify desktop app or play Spotify in a separate browser.
- **It needs free space.** SongBar keeps clear of your icons and of other apps' taskbar widgets. When space is tight it shortens the song text, then moves to another gap, so it may not stay where you put it. If nothing fits, it hides and leaves a tray icon.
- **Windows has no official way to add this kind of widget to the Windows 11 taskbar.** SongBar attaches its own window to it, so a Windows update could break it.
- It appears only on the main display's taskbar.

## Build

You need Visual Studio 2022 or its Build Tools, with the **Desktop development with C++** workload. In *Developer PowerShell for VS 2022*, run this in the project folder:

```powershell
cmake -B build
cmake --build build --config Release
```

The app is built to `build\Release\SongBar.exe`.

Three small test tools are built alongside it:

- `media_test.exe` lists what Windows reports as playing and which one SongBar would pick. Include its output when reporting a detection problem, after removing any titles you want to keep private.
- `placement_test.exe` checks where the widget goes at different display scales.
- `taskbar_test.exe` puts a plain test box on the taskbar. Right-click the box to close it.

## How it works

SongBar reads song details from the Windows media controls, the same source as the media panel in Windows, and sends its button presses back through them. It does not use the Spotify API, connect to Spotify's servers, or read or change Spotify's files.

## License

[MIT](LICENSE)

SongBar is an independent project. It is not affiliated with, endorsed by or sponsored by Spotify. Spotify is a trademark of Spotify AB.
