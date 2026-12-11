// The plaintext inside an encrypted clip: a timestamp, the source host name
// and a list of entries, compressed with LZNT1 when that makes it smaller.
// See docs/protocol.md for the byte layout.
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
    // e.g. "slides, text, image (12.3 KB)"
    std::string describe() const;
};

// compress=false is for tests.
Bytes serialize_payload(const Payload& p, bool compress = true);
// Returns false on malformed input. Unknown entry kinds are skipped.
bool parse_payload(const Bytes& b, Payload& out);

// Serializes p into out, dropping the lowest-priority entries (see
// formats.cpp) while the result is larger than limit. Names of dropped
// entries are appended to *dropped. Returns false if even a single entry
// does not fit.
bool fit_payload(Payload& p, size_t limit, Bytes& out, std::vector<std::string>* dropped);
