// Settings stored in net-clipboard.ini next to the exe.
#pragma once

#include <string>

#include "crypto_win.h"
#include "util.h"

inline constexpr wchar_t kDefaultSendHotkey[] = L"Ctrl+Alt+Shift+C";
inline constexpr wchar_t kDefaultFetchHotkey[] = L"Ctrl+Alt+Shift+V";

enum class ProxyMode { System, Manual, None };

const char* proxy_mode_name(ProxyMode m);

struct ProxyOptions {
    ProxyMode mode = ProxyMode::System;  // System: Windows/browser settings incl. PAC
    std::wstring address;                // Manual only: host:port
    bool windows_auth = true;            // log in to the proxy with the Windows account (NTLM/Kerberos)

    std::string describe() const;  // for the log
};

// Accepts "host:port" (an http:// prefix and trailing slash are stripped).
// Returns false if malformed.
bool normalize_proxy_address(const std::wstring& in, std::wstring& out);

struct Config {
    Mode mode = Mode::Unset;
    std::wstring server;    // e.g. https://clip.example.com
    std::wstring username;  // used only for key derivation; never sent
    std::string key_blob;   // hex of DPAPI-protected (id || key); empty if not set
    std::wstring send_hotkey = kDefaultSendHotkey;
    std::wstring fetch_hotkey = kDefaultFetchHotkey;
    bool paste_after_fetch = true;
    ProxyOptions proxy;

    bool complete() const { return mode != Mode::Unset && !server.empty() && !username.empty() && !key_blob.empty(); }
};

std::wstring config_path();
void load_config(Config& c, const std::wstring& path = config_path());
bool save_config(const Config& c, const std::wstring& path = config_path());

// Converts between Keys and the DPAPI-protected hex string stored in the INI.
bool protect_keys(const Keys& k, std::string& blob_hex);
bool unprotect_keys(const std::string& blob_hex, Keys& k);
