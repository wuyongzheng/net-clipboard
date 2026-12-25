// Parsing hotkey strings such as "Ctrl+Alt+Shift+V".
#pragma once

#include <windows.h>

#include <string>

#include "protocol.h"

// Modifiers: Ctrl, Alt, Shift, Win (case-insensitive, any order). Key: A-Z,
// 0-9, F1-F24, Insert, Delete, Home, End, PageUp, PageDown, Pause, Space.
// At least one modifier is required. *mods receives MOD_* flags.
bool parse_hotkey(const std::wstring& s, UINT* mods, UINT* vk);

// Check active shortcuts against each other and the Ctrl+V sent by Fetch
// and paste. Null means there is no conflict.
const wchar_t* hotkey_conflict(Mode mode, const std::wstring& send, const std::wstring& fetch);
