// The allow-list of clipboard formats that are transferred. See
// docs/protocol.md for the rationale of each entry.
#pragma once

#include "protocol.h"

enum class FormatKind {
    UnicodeText,  // CF_UNICODETEXT; data cut after the terminating NUL
    Text8,        // 8-bit text (HTML, RTF); data cut after the terminating NUL
    Bytes,        // opaque bytes, transferred unchanged
    Png,          // "PNG"; the copier converts CF_DIB to it, the paster also sets CF_DIB
    Emf,          // CF_ENHMETAFILE, transferred as GetEnhMetaFileBits() bytes
};

constexpr char kPngFormat[] = "PNG";
constexpr char kEmfFormat[] = "CF_ENHMETAFILE";
constexpr uint8_t kTextId = 1;
constexpr uint8_t kByteStringId = 10;  // Separate entry kind, never a Windows clipboard format.

struct FormatSpec {
    uint8_t id;            // NCM1 metadata
    const char* name;      // NCP5 entry name
    FormatKind kind;
    int priority;          // lowest dropped first
    const char* friendly;  // short tray notification
    const char* label;     // info display and JSON
};

// Both lookups return nullptr for unsupported clipboard formats.
const FormatSpec* find_format(const std::string& name);
const FormatSpec* find_format(uint8_t id);
