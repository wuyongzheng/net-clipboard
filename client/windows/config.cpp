#include "config.h"

#include <windows.h>

static const wchar_t kSection[] = L"net-clipboard";

const char* proxy_mode_name(ProxyMode m) {
    switch (m) {
        case ProxyMode::Manual: return "manual";
        case ProxyMode::None: return "none";
        default: return "system";
    }
}

std::string ProxyOptions::describe() const {
    std::string s;
    if (mode == ProxyMode::System) s = "Windows proxy settings";
    if (mode == ProxyMode::Manual) s = "proxy " + to_utf8(address);
    if (mode == ProxyMode::None) return "direct connection";
    return s + (windows_auth ? ", Windows login for proxy" : ", no proxy login");
}

bool normalize_proxy_address(const std::wstring& in, std::wstring& out) {
    std::wstring s = trim(in);
    if (s.size() >= 7 && _wcsnicmp(s.c_str(), L"http://", 7) == 0) s = s.substr(7);
    while (!s.empty() && s.back() == L'/') s.pop_back();
    size_t colon = s.rfind(L':');
    if (colon == std::wstring::npos || colon == 0 || colon + 1 == s.size()) return false;
    for (size_t i = 0; i < colon; i++)
        if (s[i] <= L' ' || s[i] == L'/' || s[i] == L'@') return false;
    unsigned port = 0;
    for (size_t i = colon + 1; i < s.size(); i++) {
        if (s[i] < L'0' || s[i] > L'9') return false;
        port = port * 10 + (s[i] - L'0');
        if (port > 65535) return false;
    }
    if (port == 0) return false;
    out = s;
    return true;
}

std::wstring config_path() { return exe_dir() + L"net-clipboard.ini"; }

bool load_config(Config& c, const std::wstring& path) {
    c = Config{};
    // Enumerate names so even an empty username counts as a legacy setting.
    std::wstring names(32768, L'\0');
    GetPrivateProfileStringW(kSection, nullptr, L"", names.data(), (DWORD)names.size(), path.c_str());
    for (const wchar_t* name = names.c_str(); *name; name += wcslen(name) + 1)
        if (_wcsicmp(name, L"username") == 0) return false;

    auto get = [&](const wchar_t* key) {
        std::wstring buf(4096, L'\0');
        DWORD n = GetPrivateProfileStringW(kSection, key, L"", buf.data(), (DWORD)buf.size(), path.c_str());
        buf.resize(n);
        return trim(buf);
    };
    c.mode = parse_mode(to_utf8(get(L"mode")));
    c.server = get(L"server");
    c.key_blob = to_utf8(get(L"key"));
    auto send = get(L"send_hotkey");
    auto fetch = get(L"fetch_hotkey");
    // Legacy hotkey has a known direction only in a single-purpose mode.
    if (send.empty() && c.mode == Mode::Copier) send = get(L"hotkey");
    if (fetch.empty() && c.mode == Mode::Paster) fetch = get(L"hotkey");
    if (!send.empty()) c.send_hotkey = send;
    if (!fetch.empty()) c.fetch_hotkey = fetch;
    std::wstring paste = get(L"paste_after_fetch");
    c.paste_after_fetch = paste != L"0";
    std::wstring proxy = get(L"proxy");
    if (proxy == L"manual") c.proxy.mode = ProxyMode::Manual;
    if (proxy == L"none") c.proxy.mode = ProxyMode::None;
    c.proxy.address = get(L"proxy_address");
    c.proxy.windows_auth = get(L"proxy_windows_auth") != L"0";
    if (c.proxy.mode == ProxyMode::Manual && !normalize_proxy_address(c.proxy.address, c.proxy.address))
        c.proxy.mode = ProxyMode::System;  // invalid manual address: fall back
    return true;
}

bool save_config(const Config& c, const std::wstring& path) {
    // The profile API writes UTF-16 only if the file already starts with a
    // UTF-16LE BOM; create it that way so non-ASCII settings survive.
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) return false;
        const uint8_t bom[2] = {0xff, 0xfe};
        DWORD written;
        WriteFile(h, bom, 2, &written, nullptr);
        CloseHandle(h);
    }
    auto put = [&](const wchar_t* key, const std::wstring& v) {
        return WritePrivateProfileStringW(kSection, key, v.c_str(), path.c_str()) != 0;
    };
    bool ok = put(L"mode", from_utf8(mode_name(c.mode))) && put(L"server", c.server) &&
              put(L"key", from_utf8(c.key_blob)) &&
              put(L"send_hotkey", c.send_hotkey) && put(L"fetch_hotkey", c.fetch_hotkey) &&
              put(L"paste_after_fetch", c.paste_after_fetch ? L"1" : L"0") &&
              put(L"proxy", from_utf8(proxy_mode_name(c.proxy.mode))) && put(L"proxy_address", c.proxy.address) &&
              put(L"proxy_windows_auth", c.proxy.windows_auth ? L"1" : L"0");
    WritePrivateProfileStringW(nullptr, nullptr, nullptr, path.c_str());  // flush
    return ok;
}

bool protect_keys(const Keys& k, std::string& blob_hex) {
    Bytes plain = k.id;
    plain.insert(plain.end(), k.key.begin(), k.key.end());
    Bytes prot;
    bool ok = dpapi_protect(plain, prot);
    wipe(plain);
    if (ok) blob_hex = hex_encode(prot);
    return ok;
}

bool unprotect_keys(const std::string& blob_hex, Keys& k) {
    Bytes prot, plain;
    if (!hex_decode(blob_hex, prot) || !dpapi_unprotect(prot, plain) || plain.size() != 64) {
        wipe(plain);
        return false;
    }
    k.id.assign(plain.begin(), plain.begin() + 32);
    k.key.assign(plain.begin() + 32, plain.end());
    wipe(plain);
    return true;
}
