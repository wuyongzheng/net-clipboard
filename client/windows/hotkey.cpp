#include "hotkey.h"

#include <cwctype>

#include "util.h"

static std::wstring lower(std::wstring s) {
    for (auto& c : s) c = (wchar_t)towlower(c);
    return s;
}

static bool parse_key(const std::wstring& k, UINT* vk) {
    if (k.size() == 1) {
        wchar_t c = (wchar_t)towupper(k[0]);
        if ((c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9')) {
            *vk = c;
            return true;
        }
        return false;
    }
    std::wstring l = lower(k);
    if (l[0] == L'f' && l.size() <= 3) {
        int n = 0;
        for (size_t i = 1; i < l.size(); i++) {
            if (!iswdigit(l[i])) return false;
            n = n * 10 + (l[i] - L'0');
        }
        if (n >= 1 && n <= 24) {
            *vk = VK_F1 + n - 1;
            return true;
        }
        return false;
    }
    static const struct {
        const wchar_t* name;
        UINT vk;
    } names[] = {
        {L"insert", VK_INSERT}, {L"delete", VK_DELETE}, {L"home", VK_HOME},   {L"end", VK_END},
        {L"pageup", VK_PRIOR},  {L"pagedown", VK_NEXT}, {L"pause", VK_PAUSE}, {L"space", VK_SPACE},
    };
    for (const auto& n : names)
        if (l == n.name) {
            *vk = n.vk;
            return true;
        }
    return false;
}

bool parse_hotkey(const std::wstring& s, UINT* mods, UINT* vk) {
    *mods = 0;
    *vk = 0;
    std::wstring rest = s;
    bool have_key = false;
    while (!rest.empty()) {
        size_t plus = rest.find(L'+');
        std::wstring tok = trim(rest.substr(0, plus));
        rest = plus == std::wstring::npos ? L"" : rest.substr(plus + 1);
        if (tok.empty() || have_key) return false;  // empty token or key not last
        std::wstring l = lower(tok);
        if (l == L"ctrl" || l == L"control")
            *mods |= MOD_CONTROL;
        else if (l == L"alt")
            *mods |= MOD_ALT;
        else if (l == L"shift")
            *mods |= MOD_SHIFT;
        else if (l == L"win")
            *mods |= MOD_WIN;
        else if (parse_key(tok, vk))
            have_key = true;
        else
            return false;
        if (plus == std::wstring::npos) break;
        if (rest.empty()) return false;  // trailing '+'
    }
    return have_key && *mods != 0;
}

const wchar_t* hotkey_conflict(Mode mode, const std::wstring& send, const std::wstring& fetch) {
    if (!can_fetch(mode)) return nullptr;
    UINT sm, sk, fm, fk;
    bool valid_fetch = parse_hotkey(fetch, &fm, &fk);
    if (valid_fetch && fm == MOD_CONTROL && fk == 'V')
        return L"Choose a different Fetch hotkey. Fetch and paste uses Ctrl+V.";
    if (!can_send(mode) || !parse_hotkey(send, &sm, &sk)) return nullptr;
    if (sm == MOD_CONTROL && sk == 'V')
        return L"Choose a different Send hotkey. Fetch and paste uses Ctrl+V.";
    if (valid_fetch && sm == fm && sk == fk)
        return L"Send and Fetch must use different hotkeys.";
    return nullptr;
}
