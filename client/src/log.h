// Diagnostic log file next to the exe (net-clipboard.log), rotated to
// net-clipboard.log.1 at 1 MB. Thread-safe.
//
// Never log clipboard content, passwords or keys.
#pragma once

#include <string>

void log_init(const std::wstring& path);
void log_info(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void log_error(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
std::wstring log_path();
