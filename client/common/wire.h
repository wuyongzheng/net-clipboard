#pragma once
#include "protocol.h"

namespace wire {

struct Writer {
    Bytes b;
    void u8(uint8_t v) { b.push_back(v); }
    void u16(uint16_t v) { put(v, 2); }
    void u32(uint32_t v) { put(v, 4); }
    void u64(uint64_t v) { put(v, 8); }
    void put(uint64_t v, int n) {
        for (int i = 0; i < n; i++) b.push_back((uint8_t)(v >> (8 * i)));
    }
    void raw(const void* p, size_t n) {
        if (n) b.insert(b.end(), (const uint8_t*)p, (const uint8_t*)p + n);
    }
    void short_str(const std::string& s) {
        u8(static_cast<uint8_t>(s.size()));
        raw(s.data(), s.size());
    }
    void str(const std::string& s) {
        size_t n = s.size();
        u16((uint16_t)n);
        raw(s.data(), n);
    }
};

struct Reader {
    const Bytes& b;
    size_t pos = 0;
    bool ok = true;
    explicit Reader(const Bytes& bytes) : b(bytes) {}
    bool need(size_t n) {
        if (!ok || b.size() - pos < n) ok = false;
        return ok;
    }
    uint64_t get(int n) {
        if (!need(n)) return 0;
        uint64_t v = 0;
        for (int i = 0; i < n; i++) v |= (uint64_t)b[pos + i] << (8 * i);
        pos += n;
        return v;
    }
    uint8_t u8() { return (uint8_t)get(1); }
    uint16_t u16() { return (uint16_t)get(2); }
    uint32_t u32() { return (uint32_t)get(4); }
    uint64_t u64() { return get(8); }
    std::string str() { return string_bytes(u16()); }
    std::string short_str() { return string_bytes(u8()); }
    std::string string_bytes(size_t n) {
        if (!need(n)) return {};
        std::string s((const char*)b.data() + pos, n);
        pos += n;
        return s;
    }
    Bytes bytes(uint32_t n) {
        if (!need(n)) return {};
        Bytes v(b.begin() + pos, b.begin() + pos + n);
        pos += n;
        return v;
    }
};

}  // namespace wire
