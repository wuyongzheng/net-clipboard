#include "payload.h"

#include <cstring>

#include "compress.h"
#include "text.h"
#include "wire.h"

static const char kPayloadMagic[4] = {'N', 'C', 'P', '5'};
static const uint8_t kStored = 0, kZstd = 1;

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
        if (e.is_path()) return true;
    return false;
}

// Layout: magic, u8 compression, u32 raw body size, body (compressed or not).
Bytes serialize_payload(const Payload& p, bool compress) {
    if (p.host.size() > 65535 || !valid_utf8(p.host)) return {};
    size_t size = kBodyHeader + p.host.size();
    for (const auto& e : p.entries) {
        if (e.name.size() > 65535 || e.data.size() > kMaxPayloadRaw || !valid_utf8(e.name)) return {};
        if (e.is_path() && !valid_relative_path(e.name, nullptr)) return {};
        if (e.kind == EntryKind::ByteString && (p.entries.size() != 1 || !e.name.empty())) return {};
        size += kEntryHeader + e.name.size() + e.data.size();
        if (size > kMaxPayloadRaw) return {};
    }
    wire::Writer w;
    w.b.reserve(size);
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
    bool packed_ok = compress && zstd_compress(body, packed) && packed.size() < body.size();
    wire::Writer out;
    out.b.reserve(9 + (packed_ok ? packed.size() : body.size()));
    out.raw(kPayloadMagic, 4);
    out.u8(packed_ok ? kZstd : kStored);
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
    } else if (method == kZstd) {
        if (!zstd_decompress(packed.data() + header, packed.size() - header, raw_size, body)) return false;
    } else {
        return false;
    }
    wire::Reader r(body);
    out = Payload{};
    out.created_unix_ms = r.u64();
    out.host = r.str();
    if (!valid_utf8(out.host)) return false;
    uint32_t count = r.u32();
    for (uint32_t i = 0; i < count && r.ok; i++) {
        Entry e;
        uint8_t kind = r.u8();
        e.name = r.str();
        if (!valid_utf8(e.name)) return false;
        e.mtime = r.u64();
        e.attrs = r.u32();
        uint32_t len = r.u32();
        e.data = r.bytes(len);
        if (r.ok && kind >= (uint8_t)EntryKind::ClipboardFormat && kind <= (uint8_t)EntryKind::ByteString) {
            e.kind = (EntryKind)kind;
            if (e.is_path() && !valid_relative_path(e.name, nullptr)) return false;
            if (e.kind == EntryKind::Directory && len != 0) return false;
            if (e.kind == EntryKind::ByteString && (count != 1 || !e.name.empty())) return false;
            out.entries.push_back(std::move(e));
        }
    }
    return r.ok && r.pos == body.size();
}
