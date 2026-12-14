// Small helpers shared by all modules.
#pragma once

#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

#include "../res/version.h"

using Bytes = std::vector<uint8_t>;

std::string to_utf8(const std::wstring& s);
std::wstring from_utf8(const std::string& s);

std::string hex_encode(const uint8_t* p, size_t n);
inline std::string hex_encode(const Bytes& b) { return hex_encode(b.data(), b.size()); }
bool hex_decode(const std::string& s, Bytes& out);

// Human-readable size, e.g. "12.3 KB".
std::string format_size(uint64_t n);

// Message for a Win32 or WinINet error code, without trailing newline.
std::string win_error_message(DWORD code);

// Directory containing the running exe, with trailing backslash.
std::wstring exe_dir();

// Unix time in milliseconds.
uint64_t now_unix_ms();

std::wstring trim(const std::wstring& s);

// Securely zero a buffer.
void wipe(Bytes& b);
