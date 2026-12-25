#pragma once
#include <windows.h>
#include "protocol.h"

std::string to_utf8(const std::wstring& s);
std::wstring from_utf8(const std::string& s);

// Message for a Win32 or WinINet error code, without trailing newline.
std::string win_error_message(DWORD code);

// Directory containing the running exe, with trailing backslash.
std::wstring exe_dir();

// Unix time in milliseconds.
uint64_t now_unix_ms();

std::wstring trim(const std::wstring& s);
