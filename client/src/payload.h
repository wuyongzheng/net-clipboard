// The plaintext inside an encrypted clip: a timestamp, the source host name
// and a list of entries (clipboard formats, files and folders), compressed
// with LZNT1 when that makes it smaller. See docs/protocol.md for the byte
// layout.
#pragma once

#include <string>

#include "util.h"

// Largest uncompressed payload either side accepts.
constexpr size_t kMaxPayloadRaw = 256u * 1024 * 1024;

enum class EntryKind : uint8_t {
    ClipboardFormat = 1,  // name = clipboard format name, data = raw bytes
    File = 2,             // name = relative path ('/'-separated), data = contents
    Directory = 3,        // name = relative path, no data
};

struct Entry {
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
    // e.g. "slides, text, image (12.3 KB)" or "3 files, 1 folder (2.1 MB)"
    std::string describe() const;
};

// compress=false is for tests.
Bytes serialize_payload(const Payload& p, bool compress = true);
// Returns false on malformed input. Unknown entry kinds are skipped.
bool parse_payload(const Bytes& b, Payload& out);

// Serializes p into out, dropping the lowest-priority clipboard formats
// (see formats.cpp) while the result is larger than limit. Files and folders
// are never dropped, nor is the last remaining entry. Names of dropped
// entries are appended to *dropped. Returns false if the result does not fit;
// out then holds the smallest serialization tried.
bool fit_payload(Payload& p, size_t limit, Bytes& out, std::vector<std::string>* dropped);
