#include "info.h"

#include <algorithm>
#include <ctime>

#include "crypto.h"
#include "text.h"
#include "wire.h"

namespace {
// The index is the permanent NCM1 format ID. Keep it independent of Windows
// format numbers (registered at runtime) and clipboard preference order.
struct FormatName { const char* wire; const char* label; };
constexpr FormatName formats[] = {
    {"", ""},
    {kTextFormat, "Plain text"},
    {"PowerPoint 14.0 Slides Package", "PowerPoint slides"},
    {"Art::GVML ClipFormat", "Office shapes"},
    {"Biff12", "Excel Biff12"},
    {"Rich Text Format", "Rich text"},
    {"HTML Format", "HTML"},
    {"PNG", "PNG"},
    {"XML Spreadsheet", "XML Spreadsheet"},
    {"CF_ENHMETAFILE", "Enhanced metafile"},
    {"", "Byte string"},
};
constexpr uint8_t byte_string = 10;
constexpr size_t name_budget = 200;

bool control(unsigned char c) { return c < 32 || c == 127; }

uint8_t format_id(const Entry& e) {
    if (e.kind == EntryKind::ByteString) return byte_string;
    for (uint8_t i = 1; i < byte_string; ++i)
        if (e.name == formats[i].wire) return i;
    return 0;
}

std::string local_date(uint64_t seconds) {
    time_t t = static_cast<time_t>(seconds);
    // Called only on the CLI main thread or the Windows UI thread.
    auto tm = std::localtime(&t);
    char buf[64];
    if (!tm || !std::strftime(buf, sizeof buf, "%Y-%m-%d %H:%M:%S", tm)) return "unknown";
    return buf;
}
}  // namespace

const char* ClipInfo::Format::label() const { return ::formats[id].label; }

bool ClipInfo::has_string() const {
    for (const auto& f : formats)
        if (f.id == 1 || f.id == byte_string) return true;
    return false;
}

uint64_t age_seconds(uint64_t created_ms) {
    uint64_t now = std::time(nullptr);
    return now > created_ms / 1000 ? now - created_ms / 1000 : 0;
}

std::string format_age(uint64_t created_ms) {
    auto s = age_seconds(created_ms);
    if (s < 10) return "just now";
    if (s < 120) return std::to_string(s) + " s ago";
    if (s < 7200) return std::to_string(s / 60) + " min ago";
    if (s < 172800) return std::to_string(s / 3600) + " h ago";
    return std::to_string(s / 86400) + " days ago";
}

Bytes serialize_info(const Payload& p, size_t packed_size) {
    Bytes revision(16);
    if (!random_bytes(revision.data(), revision.size())) return {};
    std::string host = p.host.substr(0, 64);
    std::replace_if(host.begin(), host.end(), control, '?');
    while (!valid_utf8(host)) host.pop_back();
    uint32_t files = 0, dirs = 0;
    bool truncated = false;
    wire::Writer types, names;
    uint8_t count = 0;
    std::vector<std::string> seen;  // bounded by the preview budget
    bool included[byte_string + 1]{};
    for (const auto& e : p.entries) {
        if (!e.is_path()) {
            uint8_t id = format_id(e);
            if (!id || included[id]) continue;
            included[id] = true;
            types.u8(id);
            types.u32(static_cast<uint32_t>(e.data.size()));
            continue;
        }
        bool dir = e.kind == EntryKind::Directory;
        if (dir) ++dirs;
        else ++files;
        size_t slash = e.name.find('/');
        auto top = e.name.substr(0, slash);
        if (std::find(seen.begin(), seen.end(), top) != seen.end()) continue;
        if (names.b.size() + 2 + top.size() > name_budget) {
            truncated = true;
            continue;
        }
        seen.push_back(top);
        names.u8(dir || slash != e.name.npos);
        names.short_str(top);
        ++count;
    }
    wire::Writer out;
    out.raw("NCM1", 4);
    out.raw(revision.data(), revision.size());
    out.u64(p.created_unix_ms);
    out.u32(static_cast<uint32_t>(p.data_size()));
    out.u32(static_cast<uint32_t>(packed_size));
    out.u32(files);
    out.u32(dirs);
    out.u8(truncated);
    out.short_str(host);
    out.u8(static_cast<uint8_t>(types.b.size() / 5));
    out.raw(types.b.data(), types.b.size());
    out.u8(count);
    out.raw(names.b.data(), names.b.size());
    return std::move(out.b);
}

bool parse_info(const Bytes& in, ClipInfo& info) {
    if (in.size() > kMaxInfo) return false;
    wire::Reader r(in);
    if (r.string_bytes(4) != "NCM1") return false;
    ClipInfo m;
    m.revision = hex_encode(r.bytes(16));
    m.created_ms = r.u64();
    m.original_size = r.u32();
    m.packed_size = r.u32();
    m.files = r.u32();
    m.directories = r.u32();
    uint8_t flags = r.u8();
    m.names_truncated = (flags & 1) != 0;
    m.host = r.short_str();
    if (!r.ok || flags > 1 || m.host.size() > 64 || !valid_utf8(m.host) ||
        std::any_of(m.host.begin(), m.host.end(), control) || m.original_size > kMaxPayloadRaw ||
        m.packed_size > kMaxPayload) return false;
    bool seen[byte_string + 1]{};
    unsigned n = r.u8();
    for (unsigned i = 0; i < n; ++i) {
        uint8_t id = r.u8();
        if (!id || id > byte_string || seen[id]) return false;
        seen[id] = true;
        m.formats.push_back({id, r.u32()});
    }
    n = r.u8();
    size_t start = r.pos;
    for (unsigned i = 0; i < n; ++i) {
        uint8_t dir = r.u8();
        auto name = r.short_str();
        if (!r.ok || dir > 1 || name.find('/') != name.npos || !valid_relative_path(name, nullptr)) return false;
        m.names.push_back({name, dir != 0});
    }
    if (!r.ok || r.pos != in.size() || r.pos - start > name_budget) return false;
    info = std::move(m);
    return true;
}

std::string describe_info(const ClipInfo& m) {
    std::string s = "Copied: " + local_date(m.created_ms / 1000) + " (" + format_age(m.created_ms) + ")\n";
    s += "Expires: " + (m.expires ? local_date(m.expires) : std::string("none reported")) + "\n";
    s += "From: " + m.host + "\nRevision: " + m.revision + "\n";
    s += "Original: " + format_size(m.original_size) + "\nPacked: " + format_size(m.packed_size) + "\n";
    if (m.has_files()) {
        s += "Files: " + std::to_string(m.files) + "\nDirectories: " + std::to_string(m.directories) + "\n";
        for (const auto& name : m.names) s += "  " + name.name + (name.directory ? "/\n" : "\n");
        if (m.names_truncated) s += "  (some names omitted)\n";
    }
    if (!m.formats.empty()) s += "Formats:\n";
    for (const auto& f : m.formats) s += std::string("  ") + f.label() + "  " + format_size(f.size) + "\n";
    return s;
}
