#include "settings.h"

#include <cwctype>

#include <commctrl.h>

#include "res/resource.h"
#include "hotkey.h"
#include "log.h"

namespace {

struct Ctx {
    Config* cfg;
    Keys* keys;
    bool keys_valid;
    Mode mode;  // currently selected
};

std::wstring get_text(HWND dlg, int id) {
    HWND h = GetDlgItem(dlg, id);
    int n = GetWindowTextLengthW(h);
    std::wstring s(n + 1, L'\0');
    GetWindowTextW(h, s.data(), n + 1);
    s.resize(n);
    return s;
}

void update_mode_controls(HWND dlg, Mode mode) {
    EnableWindow(GetDlgItem(dlg, IDC_SEND_HOTKEY), can_send(mode));
    EnableWindow(GetDlgItem(dlg, IDC_FETCH_HOTKEY), can_fetch(mode));
    EnableWindow(GetDlgItem(dlg, IDC_PASTE), can_fetch(mode));
    int id = mode == Mode::Both ? IDI_BOTH : mode == Mode::Paster ? IDI_PASTER : IDI_COPIER;
    HICON icon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(id));
    SendMessageW(dlg, WM_SETICON, ICON_SMALL, (LPARAM)icon);
    SendMessageW(dlg, WM_SETICON, ICON_BIG, (LPARAM)icon);
}

ProxyMode selected_proxy_mode(HWND dlg) {
    if (IsDlgButtonChecked(dlg, IDC_PROXY_MANUAL) == BST_CHECKED) return ProxyMode::Manual;
    if (IsDlgButtonChecked(dlg, IDC_PROXY_NONE) == BST_CHECKED) return ProxyMode::None;
    return ProxyMode::System;
}

void update_proxy_controls(HWND dlg) {
    ProxyMode m = selected_proxy_mode(dlg);
    EnableWindow(GetDlgItem(dlg, IDC_PROXY_ADDR), m == ProxyMode::Manual);
    EnableWindow(GetDlgItem(dlg, IDC_PROXY_AUTH), m != ProxyMode::None);
}

void error(HWND dlg, int focus_id, const wchar_t* msg) {
    MessageBoxW(dlg, msg, L"net-clipboard", MB_OK | MB_ICONWARNING);
    SetFocus(GetDlgItem(dlg, focus_id));
}

bool on_ok(HWND dlg, Ctx* c) {
    Config& cfg = *c->cfg;
    if (c->mode == Mode::Unset) {
        error(dlg, IDC_COPIER, L"Choose Copier, Paster or Both.");
        return false;
    }
    std::wstring server = trim(get_text(dlg, IDC_SERVER));
    std::wstring lower = server;
    for (auto& ch : lower) ch = (wchar_t)towlower(ch);
    if (lower.rfind(L"http://", 0) != 0 && lower.rfind(L"https://", 0) != 0) {
        error(dlg, IDC_SERVER, L"The server URL must start with http:// or https://");
        return false;
    }
    std::wstring user = trim(get_text(dlg, IDC_USER));
    if (user.empty()) {
        error(dlg, IDC_USER, L"Enter a username.");
        return false;
    }
    std::wstring pass = get_text(dlg, IDC_PASS);
    bool need_pass = !c->keys_valid || user != cfg.username;
    if (pass.empty() && need_pass) {
        error(dlg, IDC_PASS, L"Enter the password (it is required for a new or changed username).");
        return false;
    }
    std::wstring send = trim(get_text(dlg, IDC_SEND_HOTKEY));
    std::wstring fetch = trim(get_text(dlg, IDC_FETCH_HOTKEY));
    if (send.empty()) send = kDefaultSendHotkey;
    if (fetch.empty()) fetch = kDefaultFetchHotkey;
    UINT send_mods, send_vk, fetch_mods = 0, fetch_vk = 0;
    if (can_send(c->mode) && !parse_hotkey(send, &send_mods, &send_vk)) {
        error(dlg, IDC_SEND_HOTKEY, L"Invalid Send hotkey. Use e.g. Ctrl+Alt+Shift+C.");
        return false;
    }
    if (can_fetch(c->mode) && !parse_hotkey(fetch, &fetch_mods, &fetch_vk)) {
        error(dlg, IDC_FETCH_HOTKEY, L"Invalid Fetch hotkey. Use e.g. Ctrl+Alt+Shift+V.");
        return false;
    }
    if (auto conflict = hotkey_conflict(c->mode, send, fetch)) {
        bool reserved = fetch_mods == MOD_CONTROL && fetch_vk == 'V';
        error(dlg, reserved ? IDC_FETCH_HOTKEY : IDC_SEND_HOTKEY, conflict);
        return false;
    }

    ProxyOptions proxy;
    proxy.mode = selected_proxy_mode(dlg);
    proxy.windows_auth = IsDlgButtonChecked(dlg, IDC_PROXY_AUTH) == BST_CHECKED;
    std::wstring addr = trim(get_text(dlg, IDC_PROXY_ADDR));
    if (proxy.mode == ProxyMode::Manual) {
        if (!normalize_proxy_address(addr, proxy.address)) {
            error(dlg, IDC_PROXY_ADDR, L"Enter the proxy as host:port, e.g. proxy.example.com:8080");
            return false;
        }
    } else {
        normalize_proxy_address(addr, proxy.address);  // keep it for later, if valid
    }

    Config next = cfg;
    next.proxy = proxy;
    next.mode = c->mode;
    next.server = server;
    next.username = user;
    next.send_hotkey = send;
    next.fetch_hotkey = fetch;
    next.paste_after_fetch = IsDlgButtonChecked(dlg, IDC_PASTE) == BST_CHECKED;
    Keys keys = *c->keys;
    if (!pass.empty()) {
        HCURSOR old = SetCursor(LoadCursor(nullptr, IDC_WAIT));
        std::string err;
        bool ok = derive_keys(user, pass, keys, &err);
        SecureZeroMemory(pass.data(), pass.size() * sizeof(wchar_t));
        SetDlgItemTextW(dlg, IDC_PASS, L"");
        SetCursor(old);
        if (!ok) {
            log_error("%s", err.c_str());
            error(dlg, IDC_PASS, L"Key derivation failed. See the log for details.");
            return false;
        }
        if (!protect_keys(keys, next.key_blob)) {
            log_error("DPAPI protect failed: %s", win_error_message(GetLastError()).c_str());
            error(dlg, IDC_PASS, L"Cannot protect the key with Windows DPAPI. See the log for details.");
            return false;
        }
    }
    if (!save_config(next)) {
        std::wstring msg = L"Cannot write " + config_path() + L". Is the folder writable?";
        error(dlg, IDC_SERVER, msg.c_str());
        return false;
    }
    cfg = next;
    *c->keys = keys;
    log_info("settings saved: mode=%s server=%s username=%s send_hotkey=%s fetch_hotkey=%s paste_after_fetch=%d connection=%s%s",
             mode_name(cfg.mode), to_utf8(cfg.server).c_str(), to_utf8(cfg.username).c_str(),
             to_utf8(cfg.send_hotkey).c_str(), to_utf8(cfg.fetch_hotkey).c_str(),
             cfg.paste_after_fetch ? 1 : 0, cfg.proxy.describe().c_str(),
             pass.empty() ? "" : " (new key)");
    return true;
}

INT_PTR CALLBACK dlg_proc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp) {
    Ctx* c = (Ctx*)GetWindowLongPtrW(dlg, DWLP_USER);
    switch (msg) {
        case WM_INITDIALOG: {
            c = (Ctx*)lp;
            SetWindowLongPtrW(dlg, DWLP_USER, (LONG_PTR)c);
            const Config& cfg = *c->cfg;
            if (c->mode == Mode::Copier) CheckDlgButton(dlg, IDC_COPIER, BST_CHECKED);
            if (c->mode == Mode::Paster) CheckDlgButton(dlg, IDC_PASTER, BST_CHECKED);
            if (c->mode == Mode::Both) CheckDlgButton(dlg, IDC_BOTH, BST_CHECKED);
            if (cfg.mode != Mode::Unset) {
                EnableWindow(GetDlgItem(dlg, IDC_BOTH), FALSE);
                EnableWindow(GetDlgItem(dlg, IDC_COPIER), FALSE);
                EnableWindow(GetDlgItem(dlg, IDC_PASTER), FALSE);
                SetDlgItemTextW(dlg, IDC_MODE_NOTE, L"To change the mode, edit net-clipboard.ini and restart.");
            } else {
                SetDlgItemTextW(dlg, IDC_MODE_NOTE, L"Choose carefully: the mode cannot be changed here later.");
            }
            SetDlgItemTextW(dlg, IDC_SERVER, cfg.server.c_str());
            SetDlgItemTextW(dlg, IDC_USER, cfg.username.c_str());
            // Grey hint inside the empty field (shown even when focused). The
            // password itself is never stored, so there is nothing to show.
            SendDlgItemMessageW(dlg, IDC_PASS, EM_SETCUEBANNER, TRUE,
                                (LPARAM)(c->keys_valid ? L"Saved. Type a new one to change it."
                                                       : L"Required. Only a derived key is stored."));
            SetDlgItemTextW(dlg, IDC_SEND_HOTKEY, cfg.send_hotkey.c_str());
            SetDlgItemTextW(dlg, IDC_FETCH_HOTKEY, cfg.fetch_hotkey.c_str());
            CheckDlgButton(dlg, IDC_PASTE, cfg.paste_after_fetch ? BST_CHECKED : BST_UNCHECKED);
            CheckDlgButton(dlg,
                           cfg.proxy.mode == ProxyMode::Manual ? IDC_PROXY_MANUAL
                           : cfg.proxy.mode == ProxyMode::None ? IDC_PROXY_NONE
                                                               : IDC_PROXY_SYSTEM,
                           BST_CHECKED);
            SetDlgItemTextW(dlg, IDC_PROXY_ADDR, cfg.proxy.address.c_str());
            CheckDlgButton(dlg, IDC_PROXY_AUTH, cfg.proxy.windows_auth ? BST_CHECKED : BST_UNCHECKED);
            update_proxy_controls(dlg);
            update_mode_controls(dlg, c->mode);
            SetForegroundWindow(dlg);
            if (c->mode == Mode::Unset) {
                // Leave all three radio buttons unselected on first run.
                SetFocus(GetDlgItem(dlg, IDC_SERVER));
                return FALSE;
            }
            return TRUE;
        }
        case WM_COMMAND:
            switch (LOWORD(wp)) {
                case IDC_COPIER:
                case IDC_PASTER:
                case IDC_BOTH: {
                    if (c->cfg->mode != Mode::Unset || HIWORD(wp) != BN_CLICKED) break;
                    if (LOWORD(wp) == IDC_COPIER) c->mode = Mode::Copier;
                    if (LOWORD(wp) == IDC_PASTER) c->mode = Mode::Paster;
                    if (LOWORD(wp) == IDC_BOTH) c->mode = Mode::Both;
                    update_mode_controls(dlg, c->mode);
                    break;
                }
                case IDC_PROXY_SYSTEM:
                case IDC_PROXY_MANUAL:
                case IDC_PROXY_NONE:
                    update_proxy_controls(dlg);
                    break;
                case IDOK:
                    if (on_ok(dlg, c)) EndDialog(dlg, IDOK);
                    return TRUE;
                case IDCANCEL:
                    EndDialog(dlg, IDCANCEL);
                    return TRUE;
            }
            break;
    }
    return FALSE;
}

}  // namespace

bool run_settings_dialog(HWND parent, Config& cfg, Keys& keys, bool keys_valid) {
    Ctx c{&cfg, &keys, keys_valid, cfg.mode};
    INT_PTR r = DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_SETTINGS), parent, dlg_proc,
                                (LPARAM)&c);
    if (r == -1) log_error("DialogBoxParam failed: %s", win_error_message(GetLastError()).c_str());
    return r == IDOK;
}
