#include "payload.h"

#include <cstring>

static const char kPayloadMagic[4] = {'N', 'C', 'P', '1'};

uint64_t Payload::data_size() const {
    uint64_t n = 0;
    for (const auto& e : entries) n += e.data.size();
    return n;
}

static const char* friendly_name(const std::string& n) {
    if (n == "CF_UNICODETEXT") return "text";
    if (n == "HTML Format") return "HTML";
    if (n == "Rich Text Format") return "RTF";
    if (n == "PNG") return "image";
    return nullptr;
}

std::string Payload::describe() const {
    std::string s;
    for (const auto& e : entries) {
        if (!s.empty()) s += ", ";
        const char* f = friendly_name(e.name);
        s += f ? f : e.name;
    }
    if (s.empty()) s = "nothing";
    return s + " (" + format_size(data_size()) + ")";
}

namespace {

struct Writer {
    Bytes b;
    void u8(uint8_t v) { b.push_back(v); }
    void u16(uint16_t v) { put(v, 2); }
    void u32(uint32_t v) { put(v, 4); }
    void u64(uint64_t v) { put(v, 8); }
    void put(uint64_t v, int n) {
        for (int i = 0; i < n; i++) b.push_back((uint8_t)(v >> (8 * i)));
    }
    void raw(const void* p, size_t n) { b.insert(b.end(), (const uint8_t*)p, (const uint8_t*)p + n); }
    void str(const std::string& s) {
        size_t n = s.size() > 0xffff ? 0xffff : s.size();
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
    std::string str() {
        uint16_t n = u16();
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

}  // namespace

Bytes serialize_payload(const Payload& p) {
    Writer w;
    w.raw(kPayloadMagic, 4);
    w.u64(p.created_unix_ms);
    w.str(p.host);
    w.u32((uint32_t)p.entries.size());
    for (const auto& e : p.entries) {
        w.u8((uint8_t)e.kind);
        w.str(e.name);
        w.u32((uint32_t)e.data.size());
        w.raw(e.data.data(), e.data.size());
    }
    return std::move(w.b);
}

bool parse_payload(const Bytes& b, Payload& out) {
    Reader r(b);
    if (b.size() < 4 || memcmp(b.data(), kPayloadMagic, 4) != 0) return false;
    r.pos = 4;
    out = Payload{};
    out.created_unix_ms = r.u64();
    out.host = r.str();
    uint32_t count = r.u32();
    for (uint32_t i = 0; i < count && r.ok; i++) {
        Entry e;
        uint8_t kind = r.u8();
        e.name = r.str();
        uint32_t len = r.u32();
        e.data = r.bytes(len);
        if (r.ok && kind == (uint8_t)EntryKind::ClipboardFormat) {
            e.kind = EntryKind::ClipboardFormat;
            out.entries.push_back(std::move(e));
        }
    }
    return r.ok && r.pos == b.size();
}
