// Diagnostic log file next to the exe (net-clipboard.log), rotated to
// net-clipboard.log.1 at 1 MB. Thread-safe.
//
// Never log clipboard content, passwords or keys.
#pragma once

#include <string>

// printf format checking where the compiler supports it (GCC/Clang).
#if defined(__GNUC__)
#define NC_PRINTF(fmt_idx, args_idx) __attribute__((format(printf, fmt_idx, args_idx)))
#else
#define NC_PRINTF(fmt_idx, args_idx)
#endif

void log_init(const std::wstring& path);
void log_info(const char* fmt, ...) NC_PRINTF(1, 2);
void log_error(const char* fmt, ...) NC_PRINTF(1, 2);
std::wstring log_path();
