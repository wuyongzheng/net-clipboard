// The allow-list of clipboard formats that are transferred. See
// docs/protocol.md for the rationale of each entry.
#pragma once

#include "payload.h"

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

std::string describe(const Payload& payload);

// Windows clipboard policy. Serializes p into out, dropping the lowest-priority clipboard formats
// (see formats.cpp) while the result is larger than limit. Files and folders
// are never dropped, nor is the last remaining entry. Names of dropped
// entries are appended to *dropped. Returns false if the result does not fit;
// out then holds the smallest serialization tried.
bool fit_payload(Payload& p, size_t limit, Bytes& out, std::vector<std::string>* dropped);
