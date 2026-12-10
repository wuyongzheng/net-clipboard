#include "config.h"

#include <windows.h>

static const wchar_t kSection[] = L"net-clipboard";

const char* mode_name(Mode m) {
    switch (m) {
        case Mode::Copier: return "copier";
        case Mode::Paster: return "paster";
        default: return "unset";
    }
}

std::wstring config_path() { return exe_dir() + L"net-clipboard.ini"; }

std::wstring default_hotkey(Mode m) { return m == Mode::Copier ? L"Ctrl+Alt+Shift+C" : L"Ctrl+Alt+Shift+V"; }

static std::wstring get(const wchar_t* key) {
    std::wstring buf(4096, L'\0');
    DWORD n = GetPrivateProfileStringW(kSection, key, L"", buf.data(), (DWORD)buf.size(), config_path().c_str());
    buf.resize(n);
    return trim(buf);
}

void load_config(Config& c) {
    c = Config{};
    std::wstring mode = get(L"mode");
    if (mode == L"copier") c.mode = Mode::Copier;
    if (mode == L"paster") c.mode = Mode::Paster;
    c.server = get(L"server");
    c.username = get(L"username");
    c.key_blob = to_utf8(get(L"key"));
    c.hotkey = get(L"hotkey");
    std::wstring paste = get(L"paste_after_fetch");
    c.paste_after_fetch = paste != L"0";
}

bool save_config(const Config& c) {
    std::wstring path = config_path();
    // The profile API writes UTF-16 only if the file already starts with a
    // UTF-16LE BOM; create it that way so non-ASCII usernames survive.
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
              put(L"username", c.username) && put(L"key", from_utf8(c.key_blob)) && put(L"hotkey", c.hotkey) &&
              put(L"paste_after_fetch", c.paste_after_fetch ? L"1" : L"0");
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
