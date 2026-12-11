// The allow-list of clipboard formats that are transferred. See
// docs/protocol.md for the rationale of each entry.
#pragma once

#include <string>

enum class FormatKind {
    UnicodeText,  // CF_UNICODETEXT; data cut after the terminating NUL
    Text8,        // 8-bit text (HTML, RTF); data cut after the terminating NUL
    Bytes,        // opaque bytes, transferred unchanged
    Png,          // "PNG"; the copier converts CF_DIB to it, the paster also sets CF_DIB
    Emf,          // CF_ENHMETAFILE, transferred as GetEnhMetaFileBits() bytes
};

struct FormatSpec {
    const char* name;      // payload entry name; registered clipboard format name, or CF_* for predefined ones
    unsigned predefined;   // CF_* id for predefined formats, 0 for registered ones
    FormatKind kind;
    int priority;          // higher = more important; lowest are dropped first if a clip is too large
    const char* friendly;  // for notifications
};

// Returns nullptr if the format is not on the allow-list.
const FormatSpec* find_format(const std::string& name);

// Number of entries and access for iteration (tests, docs).
size_t format_count();
const FormatSpec& format_at(size_t i);
