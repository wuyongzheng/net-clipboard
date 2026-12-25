// The plaintext inside an encrypted clip: a timestamp, the source host name
// and a list of entries (clipboard formats, files and folders), compressed
// with Zstandard when that makes it smaller. See docs/protocol.md for the byte
// layout.
#pragma once

#include <string>

#include "protocol.h"

enum class EntryKind : uint8_t {
    ClipboardFormat = 1,  // name = clipboard format name, data = raw bytes
    File = 2,             // name = relative path ('/'-separated), data = contents
    Directory = 3,        // name = relative path, no data
    ByteString = 4,       // unnamed, unmodified bytes (Linux cs)
};

struct Entry {
    bool is_path() const { return kind == EntryKind::File || kind == EntryKind::Directory; }
    EntryKind kind = EntryKind::ClipboardFormat;
    std::string name;  // UTF-8
    Bytes data;
    uint64_t mtime = 0;  // files: last write time as a FILETIME value, 0 if unknown
    uint32_t attrs = 0;  // files: FILE_ATTRIBUTE_READONLY or 0
};

struct Payload {
    uint64_t created_unix_ms = 0;
    std::string host;  // UTF-8
    std::vector<Entry> entries;

    uint64_t data_size() const;
    // Total size of the file entries.
    uint64_t file_size() const;
    bool has_files() const;
};

// Empty result on invalid or oversized input. compress=false is for tests.
Bytes serialize_payload(const Payload& p, bool compress = true);
// Returns false on malformed input. Unknown entry kinds are skipped.
bool parse_payload(const Bytes& b, Payload& out);
