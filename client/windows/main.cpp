// net-clipboard: tray program that sends (copier) or fetches (paster) the
// clipboard through a net-clipboard server. See docs/architecture.md.
#include <windows.h>
#include <commctrl.h>
#include <objbase.h>
#include <shellapi.h>

#include <cwctype>
#include <memory>

#include "res/resource.h"
#include "clipboard.h"
#include "config.h"
#include "crypto_win.h"
#include "files.h"
#include "formats.h"
#include "hotkey.h"
#include "log.h"
#include "info.h"
#include "net.h"
#include "paste.h"
#include "payload.h"
#include "settings.h"

namespace {

const UINT WM_APP_TRAY = WM_APP + 1;
const UINT WM_APP_DONE = WM_APP + 2;
const UINT WM_APP_STATUS = WM_APP + 3;
const int kHotkeyId = 1;
const UINT kTrayId = 1;

enum Cmd { IDM_SEND = 1000, IDM_FETCH_PASTE, IDM_FETCH, IDM_INFO, IDM_SETTINGS, IDM_LOG, IDM_EXIT };

HINSTANCE g_inst;
HWND g_hwnd;
UINT g_taskbar_created;
Config g_cfg;
Keys g_keys;
bool g_keys_valid = false;
bool g_busy = false;
bool g_in_settings = false;
bool g_hotkey_registered = false;

// Status text of the running job, set by the job thread and shown in the
// tray tooltip by the UI thread.
CRITICAL_SECTION g_status_lock;
std::string g_status;
volatile LONG g_status_posted = 0;

// ---- tray ----------------------------------------------------------------

HICON mode_icon(int size, bool busy = false) {
    int id = g_cfg.mode == Mode::Paster ? (busy ? IDI_PASTER_BUSY : IDI_PASTER) : (busy ? IDI_COPIER_BUSY : IDI_COPIER);
    return (HICON)LoadImageW(g_inst, MAKEINTRESOURCEW(id), IMAGE_ICON, size, size, LR_DEFAULTCOLOR | LR_SHARED);
}

void tray_tip(NOTIFYICONDATAW& nid, const std::string& status) {
    std::wstring tip = L"net-clipboard (" + from_utf8(mode_name(g_cfg.mode)) + L")";
    if (!status.empty()) tip += L"\n" + from_utf8(status);
    lstrcpynW(nid.szTip, tip.c_str(), ARRAYSIZE(nid.szTip));
}

void tray_fill(NOTIFYICONDATAW& nid) {
    nid = {};
    nid.cbSize = sizeof nid;
    nid.hWnd = g_hwnd;
    nid.uID = kTrayId;
}

void tray_add() {
    NOTIFYICONDATAW nid;
    tray_fill(nid);
    nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP | NIF_SHOWTIP;
    nid.uCallbackMessage = WM_APP_TRAY;
    nid.hIcon = mode_icon(GetSystemMetrics(SM_CXSMICON), g_busy);
    tray_tip(nid, g_busy ? g_status : std::string());
    if (!Shell_NotifyIconW(NIM_ADD, &nid)) log_error("Shell_NotifyIcon(NIM_ADD) failed");
    nid.uVersion = NOTIFYICON_VERSION_4;
    Shell_NotifyIconW(NIM_SETVERSION, &nid);
}

// Busy icon and status text in the tooltip, or the idle state.
void tray_update(bool busy, const std::string& status) {
    NOTIFYICONDATAW nid;
    tray_fill(nid);
    nid.uFlags = NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    nid.hIcon = mode_icon(GetSystemMetrics(SM_CXSMICON), busy);
    tray_tip(nid, busy ? status : std::string());
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void tray_remove() {
    NOTIFYICONDATAW nid;
    tray_fill(nid);
    Shell_NotifyIconW(NIM_DELETE, &nid);
}

// Shows a notification; it replaces the previous one if still visible.
void notify(bool error, const std::string& title, const std::string& text, bool quiet = false) {
    NOTIFYICONDATAW nid;
    tray_fill(nid);
    nid.uFlags = NIF_INFO;
    nid.dwInfoFlags = (error ? NIIF_ERROR : NIIF_INFO) | (quiet ? NIIF_NOSOUND : 0);
    lstrcpynW(nid.szInfoTitle, from_utf8(title).c_str(), ARRAYSIZE(nid.szInfoTitle));
    lstrcpynW(nid.szInfo, from_utf8(text).c_str(), ARRAYSIZE(nid.szInfo));
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

// ---- hotkey ----------------------------------------------------------------

void register_hotkey() {
    if (g_hotkey_registered) UnregisterHotKey(g_hwnd, kHotkeyId);
    g_hotkey_registered = false;
    std::wstring hk = g_cfg.hotkey.empty() ? default_hotkey(g_cfg.mode) : g_cfg.hotkey;
    UINT mods, vk;
    if (!parse_hotkey(hk, &mods, &vk)) {
        log_error("invalid hotkey \"%s\"", to_utf8(hk).c_str());
        notify(true, "Invalid hotkey", to_utf8(hk));
        return;
    }
    if (!RegisterHotKey(g_hwnd, kHotkeyId, mods | MOD_NOREPEAT, vk)) {
        log_error("cannot register hotkey %s: %s", to_utf8(hk).c_str(), win_error_message(GetLastError()).c_str());
        notify(true, "Hotkey unavailable", to_utf8(hk) + " is used by another program. Use the tray menu or "
                                                         "choose another hotkey in Settings.");
        return;
    }
    g_hotkey_registered = true;
    log_info("registered hotkey %s", to_utf8(hk).c_str());
}

// ---- background jobs ---------------------------------------------------------

// Called on the job thread; the UI thread picks up the latest text.
void set_status(const std::string& text) {
    EnterCriticalSection(&g_status_lock);
    g_status = text;
    LeaveCriticalSection(&g_status_lock);
    if (InterlockedExchange(&g_status_posted, 1) == 0) PostMessageW(g_hwnd, WM_APP_STATUS, 0, 0);
}

std::string current_status() {
    EnterCriticalSection(&g_status_lock);
    std::string s = g_status;
    LeaveCriticalSection(&g_status_lock);
    return s;
}

enum class Action { Send, Fetch, Info };

struct Job {
    Action action;
    ClipInfo info;
    Keys keys;
    std::wstring url;
    ProxyOptions proxy;
    std::string description;
    // fetch
    bool paste = false;
    HWND target = nullptr;
    // results
    bool ok = false;
    bool intercepted = false;  // a proxy or the network answered instead of the server
    std::string fail_title;    // notification title on failure; default "Send/Fetch failed"
    std::string err;
    Payload payload;
    std::vector<std::wstring> files;  // fetch: staged top-level files for the clipboard
    DWORD ms = 0;
};

std::string host_name() {
    wchar_t buf[256];
    DWORD n = 256;
    return GetComputerNameW(buf, &n) ? to_utf8(std::wstring(buf, n)) : std::string("?");
}

void run_send(Job* j) {
    // Paster: there is no upload path. net_put_clip() also refuses.
    if (net_locked_mode() != Mode::Copier) {
        j->err = "refused: upload is disabled in this mode";
        return;
    }
    set_status("Reading clipboard");
    Payload p;
    std::string seen;
    if (!read_clipboard(nullptr, p, &seen, &j->err)) return;
    log_info("clipboard formats: %s", seen.empty() ? "(empty)" : seen.c_str());
    if (!read_clipboard_files(p, set_status, &j->err)) return;
    if (p.entries.empty()) {
        j->fail_title = "Nothing to send";
        j->err = "The clipboard has no supported content.";
        return;
    }
    p.created_unix_ms = now_unix_ms();
    p.host = host_name();
    set_status("Compressing " + format_size(p.data_size()));
    std::vector<std::string> dropped;
    uint64_t raw = p.data_size(), files = p.file_size();
    Bytes plain;
    bool fits = fit_payload(p, kMaxPayload, plain, &dropped);
    for (const auto& d : dropped)
        log_info("dropped \"%s\" to stay within %s", d.c_str(), format_size(kMaxPayload).c_str());
    if (!fits) {
        j->fail_title = "Clip too large";
        j->err = plain.empty() ? "Invalid clip or uncompressed body exceeds 256 MB." :
                 "The clip is " + format_size(plain.size()) + " after compression" +
                 (files ? " (files " + format_size(files) + " before)" : std::string()) + "; this PC's limit is " +
                 format_size(kMaxPayload) + ".";
        wipe(plain);
        return;
    }
    j->description = describe(p);
    Bytes metadata = serialize_info(p, plain.size());
    p.entries.clear();
    log_info("sending %s; %s of clipboard data packed into %s", j->description.c_str(), format_size(raw).c_str(),
             format_size(plain.size()).c_str());
    Bytes blob;
    if (encrypt_blob(j->keys, metadata, plain, blob, &j->err)) {
        set_status("Uploading " + format_size(blob.size()));
        NetStatus st = net_put_clip(j->proxy, j->url, blob, &j->err);
        j->ok = st == NetStatus::Ok;
        j->intercepted = st == NetStatus::Intercepted;
    }
    wipe(plain);
}

void run_fetch(Job* j) {
    set_status("Downloading");
    Bytes blob, plain;
    DWORD last = 0;
    NetStatus st = net_get_clip(j->proxy, j->url, blob, &j->err, [&last](uint64_t done, uint64_t total) {
        DWORD now = GetTickCount();
        if (done && now - last < 200) return;
        last = now;
        std::string status = "Downloading " + format_size(done);
        if (total) status += " of " + format_size(total) + " (" + std::to_string(done * 100 / total) + "%)";
        set_status(status);
    });
    j->intercepted = st == NetStatus::Intercepted;
    if (st != NetStatus::Ok) return;
    set_status("Decrypting");
    if (!decrypt_blob(j->keys, blob, plain, &j->err)) return;
    bool parsed = parse_payload(plain, j->payload);
    wipe(plain);
    if (!parsed) {
        j->err = "clip content is malformed (sent by an incompatible version?)";
        return;
    }
    if (!prepare_clipboard(j->payload, &j->err)) return;
    j->description = describe(j->payload);
    if (j->payload.has_files()) set_status("Writing files");
    j->ok = stage_files(j->payload, staging_root(), &j->files, set_status, &j->err);
    // The clipboard needs only the formats now.
    auto& es = j->payload.entries;
    for (auto& e : es)
        if (e.kind != EntryKind::ClipboardFormat) Bytes().swap(e.data);
}

DWORD WINAPI job_thread(LPVOID arg) {
    Job* j = (Job*)arg;
    // OLE: virtual files on the clipboard; COM: image conversion.
    HRESULT hr = OleInitialize(nullptr);
    DWORD start = GetTickCount();
    switch (j->action) {
        case Action::Send: run_send(j); break;
        case Action::Fetch: run_fetch(j); break;
        case Action::Info: {
            set_status("Checking clipboard info");
            NetStatus st = net_get_info(j->proxy, j->url, j->keys, j->info, &j->err);
            j->ok = st == NetStatus::Ok;
            j->intercepted = st == NetStatus::Intercepted;
            break;
        }
    }
    wipe(j->keys.key);
    j->ms = GetTickCount() - start;
    if (SUCCEEDED(hr)) OleUninitialize();
    PostMessageW(g_hwnd, WM_APP_DONE, 0, (LPARAM)j);
    return 0;
}

bool start_job(Action action, bool paste = false, HWND target = nullptr) {
    auto j = new Job{};
    j->action = action;
    j->keys = g_keys;
    j->url = clip_url(g_cfg.server, g_keys.id);
    j->proxy = g_cfg.proxy;
    j->paste = paste;
    j->target = target;
    EnterCriticalSection(&g_status_lock);
    g_status = j->action == Action::Send ? "Starting" : "Connecting";
    LeaveCriticalSection(&g_status_lock);
    HANDLE t = CreateThread(nullptr, 0, job_thread, j, 0, nullptr);
    if (!t) {
        log_error("CreateThread failed: %s", win_error_message(GetLastError()).c_str());
        notify(true, j->action == Action::Send ? "Send failed" : "Fetch failed", "cannot start a thread");
        delete j;
        return false;
    }
    CloseHandle(t);
    g_busy = true;
    // Immediate feedback: busy icon, status tooltip and a notification.
    tray_update(true, current_status());
    if (j->action == Action::Send)
        notify(false, "Sending...", "Reading the clipboard and uploading it to the server.", true);
    else if (j->action == Action::Fetch)
        notify(false, "Fetching...", "Downloading the clip from the server.", true);
    return true;
}

bool ready_for_job() {
    if (g_busy) {
        log_info("ignored: previous operation still running");
        notify(false, "Still working", current_status() + "...", true);
        return false;
    }
    if (!g_keys_valid) {
        notify(true, "Not configured", "Open Settings from the tray menu and enter the password.");
        return false;
    }
    return true;
}

void start_send() {
    // Paster: there is no upload path. net_put_clip() also refuses.
    if (g_cfg.mode != Mode::Copier || net_locked_mode() != Mode::Copier) {
        log_error("send requested in %s mode; ignored", mode_name(g_cfg.mode));
        return;
    }
    if (!ready_for_job()) return;
    log_info("send requested");
    start_job(Action::Send);
}

void start_fetch(bool paste, HWND target) {
    if (g_cfg.mode != Mode::Paster) return;
    if (!ready_for_job()) return;
    log_info("fetching%s", paste ? (target ? " (paste afterwards)" : " (no window to paste into)") : "");
    start_job(Action::Fetch, paste, target);
}

// Shown when a proxy or the network answered instead of the server, typically
// a proxy that wants the user to confirm access to an unfamiliar site in a
// browser. Opens the configured server URL (never a URL from the response),
// so the browser goes through the proxy's own flow and ends on the server's
// root page.
void show_intercepted_dialog(const std::string& err) {
    static bool showing = false;
    if (showing) return;
    showing = true;
    std::wstring server = g_cfg.server;
    std::wstring content = from_utf8(err) + L".\n\nYour proxy may want you to confirm access to the server in a "
                           L"browser. Open " + server + L" in your browser, confirm if asked, then try again.";
    const int kOpen = 100;
    TASKDIALOG_BUTTON buttons[] = {{kOpen, L"Open in browser"}};
    TASKDIALOGCONFIG tdc{};
    tdc.cbSize = sizeof tdc;
    tdc.hInstance = g_inst;
    tdc.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION;
    tdc.dwCommonButtons = TDCBF_CLOSE_BUTTON;
    tdc.pszWindowTitle = L"net-clipboard";
    tdc.pszMainIcon = TD_WARNING_ICON;
    tdc.pszMainInstruction = L"Cannot reach the net-clipboard server";
    tdc.pszContent = content.c_str();
    tdc.cButtons = ARRAYSIZE(buttons);
    tdc.pButtons = buttons;
    tdc.nDefaultButton = kOpen;
    tdc.pfCallback = [](HWND hwnd, UINT msg, WPARAM, LPARAM, LONG_PTR) -> HRESULT {
        if (msg == TDN_CREATED) SetForegroundWindow(hwnd);
        return S_OK;
    };
    int pressed = 0;
    HRESULT hr = TaskDialogIndirect(&tdc, &pressed, nullptr, nullptr);
    if (FAILED(hr)) log_error("TaskDialogIndirect failed (HRESULT 0x%08lx)", (unsigned long)hr);
    if (pressed == kOpen) {
        std::wstring lower = server;
        for (auto& c : lower) c = (wchar_t)towlower(c);
        if (lower.rfind(L"http://", 0) == 0 || lower.rfind(L"https://", 0) == 0) {
            log_info("opening %s in the browser", to_utf8(server).c_str());
            ShellExecuteW(nullptr, L"open", server.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
    }
    showing = false;
}

INT_PTR CALLBACK info_dialog(HWND dlg, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_INITDIALOG) {
        std::wstring lines;
        for (wchar_t c : from_utf8(reinterpret_cast<const char*>(lp))) {
            if (c == L'\n') lines += L'\r';
            lines += c;
        }
        SetDlgItemTextW(dlg, IDC_INFO_TEXT, lines.c_str());
        SetFocus(GetDlgItem(dlg, IDOK));
        SetForegroundWindow(dlg);
        return FALSE;
    }
    if (msg == WM_COMMAND && (LOWORD(wp) == IDOK || LOWORD(wp) == IDCANCEL)) {
        EndDialog(dlg, IDOK);
        return TRUE;
    }
    return FALSE;
}

void on_job_done(Job* raw) {
    std::unique_ptr<Job> j(raw);
    g_busy = false;
    tray_update(false, std::string());
    if (j->intercepted) {
        notify(true, j->action == Action::Send ? "Send failed" : "Fetch failed", "The proxy or network answered instead of the server.");
        log_error("%s failed after %lu ms: %s", j->action == Action::Send ? "send" : "fetch", (unsigned long)j->ms, j->err.c_str());
        show_intercepted_dialog(j->err);
        return;
    }
    if (j->action == Action::Info) {
        std::string text = j->ok ? describe_info(j->info) : j->err;
        if (DialogBoxParamW(g_inst, MAKEINTRESOURCEW(IDD_INFO), g_hwnd, info_dialog,
                            reinterpret_cast<LPARAM>(text.c_str())) == -1)
            notify(true, "Clipboard info", "Could not open the information dialog.");
        return;
    }
    if (j->action == Action::Send) {
        if (j->ok) {
            log_info("sent %s in %lu ms", j->description.c_str(), (unsigned long)j->ms);
            notify(false, "Sent", j->description);
        } else {
            log_error("send failed after %lu ms: %s", (unsigned long)j->ms, j->err.c_str());
            notify(true, j->fail_title.empty() ? "Send failed" : j->fail_title, j->err);
        }
        return;
    }
    if (!j->ok) {
        log_error("fetch failed after %lu ms: %s", (unsigned long)j->ms, j->err.c_str());
        notify(true, "Fetch failed", j->err);
        return;
    }
    const Payload& p = j->payload;
    std::string desc = j->description, when = format_age(p.created_unix_ms);
    log_info("fetched %s in %lu ms, copied %s from %s", desc.c_str(), (unsigned long)j->ms, when.c_str(),
             p.host.c_str());
    std::string err;
    if (p.entries.empty() || !write_clipboard(g_hwnd, p, j->files, &err)) {
        if (err.empty()) err = "the clip has no supported content";
        log_error("write clipboard: %s", err.c_str());
        notify(true, "Fetch failed", err);
        return;
    }
    std::string msg = desc + ", copied " + when + " on " + p.host;
    if (!j->paste || !j->target) {
        notify(false, "On clipboard", msg);
        return;
    }
    paste_begin(j->target, [msg](bool ok, const std::string& why) {
        if (ok) {
            log_info("pasted");
            notify(false, "Pasted", msg);
        } else {
            log_info("not pasted: %s", why.c_str());
            notify(false, "On clipboard (not pasted)", why + ". Press Ctrl+V yourself.");
        }
    });
}

// ---- UI --------------------------------------------------------------------

void open_log() {
    std::wstring path = log_path();
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) log_info("log opened");
    ShellExecuteW(nullptr, L"open", L"notepad.exe", (L"\"" + path + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
}

void open_settings() {
    if (g_in_settings) return;
    g_in_settings = true;
    if (run_settings_dialog(nullptr, g_cfg, g_keys, g_keys_valid)) {
        g_keys_valid = true;
        register_hotkey();
        net_log_proxy_settings(g_cfg.proxy);
    }
    g_in_settings = false;
}

void show_menu() {
    HWND target = paste_target_before_menu();
    HMENU m = CreatePopupMenu();
    if (g_cfg.mode == Mode::Copier) {
        AppendMenuW(m, MF_STRING, IDM_SEND, L"&Send clipboard");
        SetMenuDefaultItem(m, IDM_SEND, FALSE);
    } else {
        AppendMenuW(m, MF_STRING | (target ? 0 : MF_GRAYED), IDM_FETCH_PASTE, L"Fetch and &paste");
        AppendMenuW(m, MF_STRING, IDM_FETCH, L"&Fetch to clipboard");
        SetMenuDefaultItem(m, target ? IDM_FETCH_PASTE : IDM_FETCH, FALSE);
    }
    AppendMenuW(m, MF_STRING, IDM_INFO, L"Clipboard &info...");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING | (g_in_settings ? MF_GRAYED : 0), IDM_SETTINGS, L"Se&ttings...");
    AppendMenuW(m, MF_STRING, IDM_LOG, L"Open &log");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, IDM_EXIT, L"E&xit");
    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(g_hwnd);
    UINT cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, pt.x, pt.y, 0, g_hwnd, nullptr);
    PostMessageW(g_hwnd, WM_NULL, 0, 0);
    DestroyMenu(m);
    switch (cmd) {
        case IDM_SEND: start_send(); break;
        case IDM_FETCH_PASTE: start_fetch(true, target); break;
        case IDM_FETCH: start_fetch(false, nullptr); break;
        case IDM_INFO: if (ready_for_job()) start_job(Action::Info); break;
        case IDM_SETTINGS: open_settings(); break;
        case IDM_LOG: open_log(); break;
        case IDM_EXIT: DestroyWindow(g_hwnd); break;
    }
}

void on_hotkey() {
    if (g_cfg.mode == Mode::Copier)
        start_send();
    else if (g_cfg.mode == Mode::Paster)
        start_fetch(g_cfg.paste_after_fetch, g_cfg.paste_after_fetch ? paste_target_now() : nullptr);
}

LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_APP_TRAY:
            switch (LOWORD(lp)) {
                case WM_CONTEXTMENU:
                case NIN_SELECT:
                case NIN_KEYSELECT: show_menu(); break;
            }
            return 0;
        case WM_APP_DONE: on_job_done((Job*)lp); return 0;
        case WM_APP_STATUS:
            InterlockedExchange(&g_status_posted, 0);
            if (g_busy) tray_update(true, current_status());
            return 0;
        case WM_HOTKEY:
            if (wp == kHotkeyId) on_hotkey();
            return 0;
        case WM_TIMER:
            if (wp == kPasteTimerId) paste_on_timer();
            return 0;
        case WM_ENDSESSION:
            // Shutdown or logoff: remove fetched files now rather than at the
            // next start. Startup cleanup still covers crashes and power loss.
            if (wp && g_cfg.mode == Mode::Paster) {
                log_info("session ending; removing fetched files");
                clean_staging(staging_root());
            }
            return 0;
        case WM_DESTROY:
            paste_shutdown();
            tray_remove();
            PostQuitMessage(0);
            return 0;
    }
    if (msg == g_taskbar_created && msg != 0) {
        tray_add();  // Explorer restarted
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, LPWSTR, int) {
    g_inst = inst;
    InitializeCriticalSection(&g_status_lock);
    HANDLE mutex = CreateMutexW(nullptr, FALSE, L"Local\\net-clipboard-single-instance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        MessageBoxW(nullptr, L"net-clipboard is already running. Look for its icon in the notification area.",
                    L"net-clipboard", MB_OK | MB_ICONINFORMATION);
        return 0;
    }
    log_init(exe_dir() + L"net-clipboard.log");
    log_info("net-clipboard %s starting; config %s", NC_VERSION, to_utf8(config_path()).c_str());
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    INITCOMMONCONTROLSEX icc{};
    icc.dwSize = sizeof icc;
    icc.dwICC = ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&icc);

    load_config(g_cfg);
    g_keys_valid = !g_cfg.key_blob.empty() && unprotect_keys(g_cfg.key_blob, g_keys);
    if (!g_cfg.key_blob.empty() && !g_keys_valid)
        log_error("cannot unprotect the stored key (INI copied from another PC or user?); password needed");
    if (!g_cfg.complete() || !g_keys_valid) {
        if (!run_settings_dialog(nullptr, g_cfg, g_keys, g_keys_valid)) {
            log_info("setup cancelled; exiting");
            return 0;
        }
        g_keys_valid = true;
    }
    // From here on the mode cannot change for the life of the process.
    net_lock_mode(g_cfg.mode);
    log_info("mode=%s server=%s username=%s", mode_name(g_cfg.mode), to_utf8(g_cfg.server).c_str(),
             to_utf8(g_cfg.username).c_str());
    net_log_proxy_settings(g_cfg.proxy);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = inst;
    wc.lpszClassName = L"net-clipboard";
    wc.hIcon = mode_icon(GetSystemMetrics(SM_CXICON));
    RegisterClassExW(&wc);
    g_hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, L"net-clipboard", WS_POPUP, 0, 0, 0, 0, nullptr,
                             nullptr, inst, nullptr);
    if (!g_hwnd) {
        log_error("CreateWindow failed: %s", win_error_message(GetLastError()).c_str());
        return 1;
    }
    g_taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");
    tray_add();
    register_hotkey();
    if (g_cfg.mode == Mode::Paster) {
        paste_init(g_hwnd);
        clean_staging(staging_root());  // files of fetches from earlier runs
    }

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    log_info("exiting");
    CoUninitialize();
    CloseHandle(mutex);
    return 0;
}
