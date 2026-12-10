#include "paste.h"

#include "log.h"
#include "util.h"

namespace {

HWND g_main = nullptr;
HWINEVENTHOOK g_hook = nullptr;
HWND g_last_external = nullptr;

struct State {
    bool active = false;
    HWND target = nullptr;
    DWORD started = 0;
    bool keys_released = false;
    bool activated = false;
    DWORD activated_at = 0;
    std::function<void(bool, const std::string&)> done;
} g_state;

const DWORD kKeyWaitMs = 5000;
const DWORD kActivateWaitMs = 500;

bool is_shell_window(HWND h) {
    wchar_t cls[64] = {};
    GetClassNameW(h, cls, 64);
    static const wchar_t* shell[] = {L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd", L"NotifyIconOverflowWindow",
                                     L"TopLevelWindowForOverflowXamlIsland", L"XamlExplorerHostIslandWindow",
                                     L"Progman", L"WorkerW"};
    for (auto s : shell)
        if (wcscmp(cls, s) == 0) return true;
    return false;
}

bool is_own_window(HWND h) {
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    return pid == GetCurrentProcessId();
}

bool is_external(HWND h) { return h && IsWindow(h) && !is_own_window(h) && !is_shell_window(h); }

void CALLBACK on_foreground(HWINEVENTHOOK, DWORD, HWND h, LONG, LONG, DWORD, DWORD) {
    if (is_external(h)) g_last_external = h;
}

bool modifiers_down() {
    static const int keys[] = {VK_SHIFT, VK_CONTROL, VK_MENU, VK_LWIN, VK_RWIN};
    for (int k : keys)
        if (GetAsyncKeyState(k) & 0x8000) return true;
    return false;
}

void send_ctrl_v() {
    INPUT in[4] = {};
    WORD keys[2] = {VK_CONTROL, 'V'};
    for (int i = 0; i < 4; i++) {
        WORD vk = keys[i < 2 ? i : 3 - i];
        in[i].type = INPUT_KEYBOARD;
        in[i].ki.wVk = vk;
        in[i].ki.wScan = (WORD)MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
        in[i].ki.dwFlags = i < 2 ? 0 : KEYEVENTF_KEYUP;
    }
    UINT n = SendInput(4, in, sizeof(INPUT));
    if (n != 4) log_error("SendInput sent %u of 4 events: %s", n, win_error_message(GetLastError()).c_str());
}

void finish(bool ok, const std::string& msg) {
    KillTimer(g_main, kPasteTimerId);
    auto done = std::move(g_state.done);
    g_state = State{};
    if (done) done(ok, msg);
}

}  // namespace

void paste_init(HWND main_window) {
    g_main = main_window;
    g_hook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, on_foreground, 0, 0,
                             WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    if (!g_hook) log_error("SetWinEventHook failed: %s", win_error_message(GetLastError()).c_str());
    HWND fg = GetForegroundWindow();
    if (is_external(fg)) g_last_external = fg;
}

void paste_shutdown() {
    if (g_hook) UnhookWinEvent(g_hook);
    g_hook = nullptr;
}

HWND paste_target_now() {
    HWND fg = GetForegroundWindow();
    return is_external(fg) ? fg : nullptr;
}

HWND paste_target_before_menu() { return is_external(g_last_external) ? g_last_external : nullptr; }

void paste_begin(HWND target, std::function<void(bool, const std::string&)> done) {
    if (g_state.active) finish(false, "superseded by a new paste");
    g_state = State{};
    g_state.active = true;
    g_state.target = target;
    g_state.started = GetTickCount();
    g_state.done = std::move(done);
    SetTimer(g_main, kPasteTimerId, 30, nullptr);
    paste_on_timer();
}

void paste_on_timer() {
    if (!g_state.active) {
        KillTimer(g_main, kPasteTimerId);
        return;
    }
    DWORD now = GetTickCount();
    if (!IsWindow(g_state.target)) return finish(false, "the target window was closed");
    if (!g_state.keys_released) {
        if (modifiers_down()) {
            if (now - g_state.started > kKeyWaitMs) finish(false, "modifier keys were held down too long");
            return;
        }
        g_state.keys_released = true;
    }
    HWND fg = GetForegroundWindow();
    if (fg == g_state.target) {
        send_ctrl_v();
        return finish(true, "");
    }
    if (!g_state.activated) {
        // Only take the focus back from ourselves or the taskbar (tray menu),
        // never from another program the user switched to meanwhile.
        if (fg && is_external(fg)) return finish(false, "the active window changed");
        g_state.activated = true;
        g_state.activated_at = now;
        if (!SetForegroundWindow(g_state.target)) log_info("SetForegroundWindow failed");
        return;
    }
    if (now - g_state.activated_at > kActivateWaitMs) finish(false, "could not activate the target window");
}
