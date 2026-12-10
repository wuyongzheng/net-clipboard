// Settings stored in net-clipboard.ini next to the exe.
#pragma once

#include <string>

#include "crypto.h"
#include "util.h"

enum class Mode { Unset, Copier, Paster };

const char* mode_name(Mode m);

struct Config {
    Mode mode = Mode::Unset;
    std::wstring server;    // e.g. https://clip.example.com
    std::wstring username;  // used only for key derivation; never sent
    std::string key_blob;   // hex of DPAPI-protected (id || key); empty if not set
    std::wstring hotkey;    // e.g. Ctrl+Alt+Shift+C; empty means default for mode
    bool paste_after_fetch = true;

    bool complete() const { return mode != Mode::Unset && !server.empty() && !username.empty() && !key_blob.empty(); }
};

std::wstring config_path();
std::wstring default_hotkey(Mode m);

void load_config(Config& c);
bool save_config(const Config& c);

// Converts between Keys and the DPAPI-protected hex string stored in the INI.
bool protect_keys(const Keys& k, std::string& blob_hex);
bool unprotect_keys(const std::string& blob_hex, Keys& k);
