// Parsing hotkey strings such as "Ctrl+Alt+Shift+V".
#pragma once

#include <windows.h>

#include <string>

// Modifiers: Ctrl, Alt, Shift, Win (case-insensitive, any order). Key: A-Z,
// 0-9, F1-F24, Insert, Delete, Home, End, PageUp, PageDown, Pause, Space.
// At least one modifier is required. *mods receives MOD_* flags.
bool parse_hotkey(const std::wstring& s, UINT* mods, UINT* vk);
