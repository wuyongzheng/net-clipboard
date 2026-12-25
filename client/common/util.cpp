#include "protocol.h"
#include <cstdio>

const char* mode_name(Mode mode) {
    switch (mode) {
        case Mode::Copier: return "copier";
        case Mode::Paster: return "paster";
        case Mode::Both: return "both";
        default: return "unset";
    }
}

Mode parse_mode(const std::string& name) {
    for (Mode mode : {Mode::Copier, Mode::Paster, Mode::Both})
        if (name == mode_name(mode)) return mode;
    return Mode::Unset;
}

std::string hex_encode(const uint8_t* p, size_t n) {
    static const char digits[] = "0123456789abcdef";
    std::string out(n * 2, '0');
    for (size_t i = 0; i < n; i++) {
        out[2 * i] = digits[p[i] >> 4];
        out[2 * i + 1] = digits[p[i] & 15];
    }
    return out;
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool hex_decode(const std::string& s, Bytes& out) {
    if (s.size() % 2) return false;
    out.resize(s.size() / 2);
    for (size_t i = 0; i < out.size(); i++) {
        int hi = hex_val(s[2 * i]), lo = hex_val(s[2 * i + 1]);
        if (hi < 0 || lo < 0) return false;
        out[i] = (uint8_t)(hi << 4 | lo);
    }
    return true;
}

std::string format_size(uint64_t n) {
    char buf[32];
    if (n < 1024)
        snprintf(buf, sizeof buf, "%u B", (unsigned)n);
    else if (n < 1024 * 1024)
        snprintf(buf, sizeof buf, "%.1f KB", n / 1024.0);
    else
        snprintf(buf, sizeof buf, "%.1f MB", n / (1024.0 * 1024.0));
    return buf;
}
