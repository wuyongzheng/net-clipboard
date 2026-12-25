#include "payload.h"

#include "compress.h"
#include "text.h"
#include "wire.h"

static constexpr char kPayloadMagic[] = "NCP5";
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
    w.b.reserve(9 + size);
    w.raw(kPayloadMagic, 4);
    w.u8(kStored);
    w.u32(static_cast<uint32_t>(size));
    const size_t header = w.b.size();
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
    // The stored form is already complete. Compress only the body and keep
    // the original buffer if compression fails or saves no space.
    if (compress) {
        Bytes packed(w.b.begin(), w.b.begin() + header);
        packed[4] = kZstd;
        if (append_zstd(w.b.data() + header, size, packed) && packed.size() < w.b.size())
            return packed;
    }
    return std::move(w.b);
}

static bool parse_body(wire::Reader r, Payload& out) {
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
        if (!r.ok) return false;
        // Unknown entry kinds are length-delimited and can be skipped.
        if (kind < uint8_t(EntryKind::ClipboardFormat) || kind > uint8_t(EntryKind::ByteString)) continue;
        e.kind = static_cast<EntryKind>(kind);
        if (e.is_path() && !valid_relative_path(e.name, nullptr)) return false;
        if (e.kind == EntryKind::Directory && len != 0) return false;
        if (e.kind == EntryKind::ByteString && (count != 1 || !e.name.empty())) return false;
        out.entries.push_back(std::move(e));
    }
    return r.ok && r.pos == r.b.size();
}

bool parse_payload(const Bytes& packed, Payload& out) {
    wire::Reader r(packed);
    if (r.string_bytes(4) != kPayloadMagic) return false;
    uint8_t method = r.u8();
    uint32_t raw_size = r.u32();
    if (!r.ok || raw_size > kMaxPayloadRaw) return false;
    size_t remaining = packed.size() - r.pos;
    if (method == kStored) return remaining == raw_size && parse_body(r, out);
    if (method != kZstd) return false;

    Bytes body;
    if (!zstd_decompress(packed.data() + r.pos, remaining, raw_size, body)) return false;
    return parse_body(wire::Reader(body), out);
}
