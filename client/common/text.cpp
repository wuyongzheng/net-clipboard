#include "text.h"

#include <string_view>

namespace {
// Decode one UTF-8 scalar, rejecting overlong encodings, surrogates and truncation.
bool next(std::string_view& s, uint32_t& cp) {
    uint8_t first = s.front();
    s.remove_prefix(1);
    if (first < 0x80) {
        cp = first;
        return true;
    }
    if (first < 0xc2 || first > 0xf4) return false;
    unsigned count = first < 0xe0 ? 1 : first < 0xf0 ? 2 : 3;
    if (s.size() < count) return false;
    cp = first & (0x3f >> count);
    for (unsigned i = 0; i < count; ++i) {
        uint8_t c = s[i];
        if ((c & 0xc0) != 0x80) return false;
        cp = (cp << 6) | (c & 63);
    }
    s.remove_prefix(count);
    return !(count == 2 && cp < 0x800) && !(count == 3 && cp < 0x10000) &&
           !(cp >= 0xd800 && cp <= 0xdfff) && cp <= 0x10ffff;
}

bool reserved(std::string_view part) {
    std::string base(part.substr(0, part.find('.')));
    while (!base.empty() && base.back() == ' ') base.pop_back();
    for (char& c : base)
        if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
    if (base == "CON" || base == "PRN" || base == "AUX" || base == "NUL") return true;
    if (base.compare(0, 3, "COM") && base.compare(0, 3, "LPT")) return false;
    auto n = base.substr(3);
    return (n.size() == 1 && n[0] >= '0' && n[0] <= '9') || n == "¹" || n == "²" || n == "³";
}
}  // namespace

bool valid_utf8(const std::string& text) {
    std::string_view s(text);
    uint32_t cp;
    while (!s.empty())
        if (!next(s, cp) || !cp) return false;
    return true;
}

bool valid_relative_path(const std::string& path, std::string* why) {
    auto fail = [&](const char* msg) {
        if (why) *why = msg;
        return false;
    };
    if (path.size() > 65535) return fail("path exceeds wire length");
    std::string_view rest(path);
    size_t total = 0;
    for (;;) {
        size_t slash = rest.find('/');
        auto part = rest.substr(0, slash);
        if (part.empty() || part == "." || part == "..") return fail("invalid path component");
        if (part.back() == ' ' || part.back() == '.') return fail("name ends with a space or dot");
        if (part.find_first_of("<>:\"\\|?*") != part.npos) return fail("invalid character in name");
        size_t units = 0;
        for (auto s = part; !s.empty();) {
            uint32_t cp;
            if (!next(s, cp) || cp < 32) return fail("invalid UTF-8 or control character in name");
            units += cp > 0xffff ? 2 : 1;
        }
        if (units > 255) return fail("name exceeds 255 UTF-16 units");
        if (reserved(part)) return fail("reserved device name");
        total += units;
        if (total > 30000) return fail("path too long");
        if (slash == rest.npos) return true;
        ++total;
        rest.remove_prefix(slash + 1);
    }
}

bool encode_text(const std::string& utf8, Bytes& out) {
    out.clear();
    auto put = [&](uint32_t u) {
        out.push_back(static_cast<uint8_t>(u));
        out.push_back(static_cast<uint8_t>(u >> 8));
    };
    uint32_t prev = 0;
    for (std::string_view s(utf8); !s.empty();) {
        uint32_t cp;
        if (!next(s, cp) || !cp) return false;
        if (cp == '\n' && prev != '\r') put('\r');
        prev = cp;
        if (cp > 0xffff) {
            cp -= 0x10000;
            put(0xd800 + (cp >> 10));
            put(0xdc00 + (cp & 1023));
        } else {
            put(cp);
        }
        if (out.size() >= kMaxPayloadRaw) return false;
    }
    put(0);
    return true;
}

bool decode_text(const Bytes& in, std::string& out) {
    out.clear();
    if (in.size() % 2) return false;
    auto unit = [&](size_t i) -> uint32_t { return in[i] | (in[i + 1] << 8); };
    for (size_t i = 0; i < in.size(); i += 2) {
        uint32_t cp = unit(i);
        if (!cp) return i + 2 == in.size();
        if (cp >= 0xd800 && cp <= 0xdfff) {
            i += 2;
            if (i >= in.size() || cp >= 0xdc00 || unit(i) < 0xdc00 || unit(i) > 0xdfff) return false;
            cp = 0x10000 + ((cp - 0xd800) << 10) + (unit(i) - 0xdc00);
        }
        if (cp == '\r' && i + 2 < in.size() && unit(i + 2) == '\n') continue;
        if (cp < 128) {
            out.push_back(static_cast<char>(cp));
            continue;
        }
        int n = cp < 0x800 ? 1 : cp < 0x10000 ? 2 : 3;
        out.push_back(static_cast<char>((n == 1 ? 0xc0 : n == 2 ? 0xe0 : 0xf0) | (cp >> (6 * n))));
        while (n--) out.push_back(static_cast<char>(0x80 | ((cp >> (6 * n)) & 63)));
    }
    return false;  // missing terminating NUL
}
