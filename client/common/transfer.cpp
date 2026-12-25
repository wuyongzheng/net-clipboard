#include "transfer.h"

#include "clipboard_formats.h"
#include "info.h"

bool fit_payload(Payload& p, size_t limit, Bytes& out, std::vector<std::string>* dropped) {
    for (;;) {
        out = serialize_payload(p);
        if (!out.empty() && out.size() <= limit) return true;
        if (!dropped || p.entries.size() <= 1) return false;
        // Drop the lowest-priority format; among equals, the last one.
        size_t victim = p.entries.size();
        int lowest = 0;
        for (size_t i = 0; i < p.entries.size(); i++) {
            if (p.entries[i].kind != EntryKind::ClipboardFormat) continue;
            const FormatSpec* f = find_format(p.entries[i].name);
            int prio = f ? f->priority : 0;
            if (victim == p.entries.size() || prio <= lowest) {
                lowest = prio;
                victim = i;
            }
        }
        if (victim == p.entries.size()) return false;  // only files left
        dropped->push_back(p.entries[victim].name);
        p.entries.erase(p.entries.begin() + victim);
        wipe(out);
        out = Bytes{};  // Release the previous attempt before packing again.
    }
}

bool encode_clip(const Keys& keys, Payload& p, Bytes& blob, std::string* err,
                 std::vector<std::string>* dropped) {
    blob.clear();
    Bytes packed;
    if (!fit_payload(p, kMaxPayload, packed, dropped)) {
        if (err) {
            *err = packed.empty() ? "invalid clip or uncompressed body exceeds 256 MB" :
                "packed clip exceeds 32 MB (" + format_size(p.data_size()) + " original)";
        }
        wipe(packed);
        return false;
    }
    Bytes metadata = serialize_info(p, packed.size());
    bool ok = encrypt_blob(keys, metadata, packed, blob, err);
    wipe(packed);
    if (!ok) blob.clear();
    return ok;
}

bool decode_clip(const Keys& keys, const Bytes& blob, Payload& p, std::string* err) {
    Bytes packed;
    if (!decrypt_blob(keys, blob, packed, err)) return false;
    Payload decoded;
    bool ok = parse_payload(packed, decoded);
    wipe(packed);
    if (!ok) {
        if (err) *err = "invalid or incompatible clip (expected NCP5)";
        return false;
    }
    p = std::move(decoded);
    return true;
}
