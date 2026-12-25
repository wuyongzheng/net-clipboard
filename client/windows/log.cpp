#include "log.h"

#include <windows.h>

#include <cstdarg>
#include <cstdio>

#include "util.h"

static CRITICAL_SECTION g_lock;
static bool g_ready = false;
static std::wstring g_path;
static const LONGLONG kMaxSize = 1024 * 1024;

void log_init(const std::wstring& path) {
    if (!g_ready) InitializeCriticalSection(&g_lock);
    g_path = path;
    g_ready = true;
}

std::wstring log_path() { return g_path; }

static void rotate_if_needed() {
    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (!GetFileAttributesExW(g_path.c_str(), GetFileExInfoStandard, &fad)) return;
    LONGLONG size = ((LONGLONG)fad.nFileSizeHigh << 32) | fad.nFileSizeLow;
    if (size < kMaxSize) return;
    std::wstring old = g_path + L".1";
    MoveFileExW(g_path.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING);
}

static void write_line(const char* level, const char* fmt, va_list ap) {
    static thread_local char msg[32768];
    vsnprintf(msg, sizeof msg, fmt, ap);
    SYSTEMTIME st;
    GetLocalTime(&st);
    static thread_local char line[33000];
    int n = snprintf(line, sizeof line, "%04d-%02d-%02d %02d:%02d:%02d.%03d [%s] %s\r\n", st.wYear, st.wMonth,
                     st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, level, msg);
    if (n < 0) return;
    if (n >= (int)sizeof line) n = sizeof line - 1;

    OutputDebugStringA(line);
    if (!g_ready) return;
    EnterCriticalSection(&g_lock);
    rotate_if_needed();
    HANDLE h = CreateFileW(g_path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        DWORD written;
        WriteFile(h, line, (DWORD)n, &written, nullptr);
        CloseHandle(h);
    }
    LeaveCriticalSection(&g_lock);
}

void log_info(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    write_line("INFO", fmt, ap);
    va_end(ap);
}

void log_error(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    write_line("ERROR", fmt, ap);
    va_end(ap);
}
