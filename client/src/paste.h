// Simulating Ctrl+V into the window that was active when the user asked for
// a paste. Driven by a timer on the main window.
#pragma once

#include <windows.h>

#include <functional>
#include <string>

constexpr UINT_PTR kPasteTimerId = 1;

// Starts tracking the last foreground window that is not ours or part of the
// taskbar (needed for pastes started from the tray menu).
void paste_init(HWND main_window);
void paste_shutdown();

// Foreground window to paste into, as seen now (hotkey) or before the tray
// menu was opened (menu). Returns nullptr if there is none.
HWND paste_target_now();
HWND paste_target_before_menu();

// Waits until the user has released all modifier keys, makes sure target is
// in the foreground, then sends Ctrl+V. done(ok, message) is called on the
// main thread with the outcome.
void paste_begin(HWND target, std::function<void(bool, const std::string&)> done);
void paste_on_timer();
