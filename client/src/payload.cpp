#include "payload.h"

#include <cstring>

#include "compress.h"
#include "formats.h"

static const char kPayloadMagic[4] = {'N', 'C', 'P', '3'};
static const uint8_t kStored = 0, kLznt1 = 1;

uint64_t Payload::data_size() const {
    uint64_t n = 0;
    for (const auto& e : entries) n += e.data.size();
    return n;
}

uint64_t Payload::file_size() const {
    uint64_t n = 0;
    for (const auto& e : entries)
        if (e.kind == EntryKind::File) n += e.data.size();
    return n;
}

bool Payload::has_files() const {
    for (const auto& e : entries)
        if (e.kind != EntryKind::ClipboardFormat) return true;
    return false;
}

static std::string count_of(size_t n, const char* one, const char* many) {
    return std::to_string(n) + " " + (n == 1 ? one : many);
}

std::string Payload::describe() const {
    std::string s, first_file;
    size_t files = 0, dirs = 0;
    for (const auto& e : entries) {
        if (e.kind == EntryKind::File) {
            if (files++ == 0) first_file = e.name.substr(e.name.rfind('/') + 1);
            continue;
        }
        if (e.kind == EntryKind::Directory) {
            dirs++;
            continue;
        }
        if (!s.empty()) s += ", ";
        const FormatSpec* f = find_format(e.name);
        s += f ? f->friendly : e.name;
    }
    std::string f;
    if (files == 1 && dirs == 0)
        f = "\"" + first_file + "\"";
    else if (files || dirs)
        f = count_of(files, "file", "files") + (dirs ? ", " + count_of(dirs, "folder", "folders") : "");
    if (!f.empty()) s = s.empty() ? f : f + ", " + s;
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

// Layout: magic, u8 compression, u32 raw body size, body (compressed or not).
Bytes serialize_payload(const Payload& p, bool compress) {
    Writer w;
    w.u64(p.created_unix_ms);
    w.str(p.host);
    w.u32((uint32_t)p.entries.size());
    for (const auto& e : p.entries) {
        w.u8((uint8_t)e.kind);
        w.str(e.name);
        w.u64(e.mtime);
        w.u32(e.attrs);
        w.u32((uint32_t)e.data.size());
        w.raw(e.data.data(), e.data.size());
    }
    const Bytes& body = w.b;
    Bytes packed;
    bool packed_ok = compress && lznt1_compress(body, packed) && packed.size() < body.size();
    Writer out;
    out.raw(kPayloadMagic, 4);
    out.u8(packed_ok ? kLznt1 : kStored);
    out.u32((uint32_t)body.size());
    const Bytes& data = packed_ok ? packed : body;
    out.raw(data.data(), data.size());
    return std::move(out.b);
}

bool parse_payload(const Bytes& packed, Payload& out) {
    const size_t header = 4 + 1 + 4;
    if (packed.size() < header || memcmp(packed.data(), kPayloadMagic, 4) != 0) return false;
    uint8_t method = packed[4];
    size_t raw_size = 0;
    for (int i = 0; i < 4; i++) raw_size |= (size_t)packed[5 + i] << (8 * i);
    if (raw_size > kMaxPayloadRaw) return false;
    Bytes body;
    if (method == kStored) {
        if (packed.size() - header != raw_size) return false;
        body.assign(packed.begin() + header, packed.end());
    } else if (method == kLznt1) {
        if (!lznt1_decompress(packed.data() + header, packed.size() - header, raw_size, body)) return false;
    } else {
        return false;
    }
    const Bytes& b = body;
    Reader r(b);
    out = Payload{};
    out.created_unix_ms = r.u64();
    out.host = r.str();
    uint32_t count = r.u32();
    for (uint32_t i = 0; i < count && r.ok; i++) {
        Entry e;
        uint8_t kind = r.u8();
        e.name = r.str();
        e.mtime = r.u64();
        e.attrs = r.u32();
        uint32_t len = r.u32();
        e.data = r.bytes(len);
        if (r.ok && kind >= (uint8_t)EntryKind::ClipboardFormat && kind <= (uint8_t)EntryKind::Directory) {
            e.kind = (EntryKind)kind;
            out.entries.push_back(std::move(e));
        }
    }
    return r.ok && r.pos == b.size();
}

bool fit_payload(Payload& p, size_t limit, Bytes& out, std::vector<std::string>* dropped) {
    for (;;) {
        out = serialize_payload(p);
        if (out.size() <= limit) return true;
        if (p.entries.size() <= 1) return false;
        // Drop the lowest-priority format; among equals, the last one.
        size_t victim = p.entries.size();
        int lowest = 1 << 30;
        for (size_t i = 0; i < p.entries.size(); i++) {
            if (p.entries[i].kind != EntryKind::ClipboardFormat) continue;
            const FormatSpec* f = find_format(p.entries[i].name);
            int prio = f ? f->priority : 0;
            if (prio <= lowest) {
                lowest = prio;
                victim = i;
            }
        }
        if (victim == p.entries.size()) return false;  // only files left
        if (dropped) dropped->push_back(p.entries[victim].name);
        p.entries.erase(p.entries.begin() + victim);
    }
}
