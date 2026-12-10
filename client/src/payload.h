// The plaintext inside an encrypted clip: a timestamp, the source host name
// and a list of entries. See docs/protocol.md for the byte layout.
#pragma once

#include <string>

#include "util.h"

enum class EntryKind : uint8_t {
    ClipboardFormat = 1,  // name = clipboard format name, data = raw bytes
    // v2: files and directories.
};

struct Entry {
    EntryKind kind = EntryKind::ClipboardFormat;
    std::string name;  // UTF-8
    Bytes data;
};

struct Payload {
    uint64_t created_unix_ms = 0;
    std::string host;  // UTF-8
    std::vector<Entry> entries;

    uint64_t data_size() const;
    // e.g. "text, HTML (12.3 KB)"
    std::string describe() const;
};

Bytes serialize_payload(const Payload& p);
// Returns false on malformed input. Unknown entry kinds are skipped.
bool parse_payload(const Bytes& b, Payload& out);
