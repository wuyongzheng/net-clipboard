#include "clipboard_formats.h"

// Office offers each copy in many formats; the receiving app picks the best
// one it understands and offers its usual paste options (keep source
// formatting, use destination theme, picture, ...). Formats that refer back
// to the source process or file (Embed Source, Link Source, Object
// Descriptor, Ole Private Data, DataObject, "... Internal ...") are not
// transferred: they cannot work on another PC.
// NCM1 IDs are stable across platforms, independent of Windows format numbers.
static constexpr FormatSpec kFormats[] = {
    // ID, payload name,                 kind,                   priority, tray name,      info label
    {kTextId, kTextFormat,                FormatKind::UnicodeText, 100, "text",         "Plain text"},
    {2, "PowerPoint 14.0 Slides Package", FormatKind::Bytes,        95, "slides",       "PowerPoint slides"},
    {3, "Art::GVML ClipFormat",           FormatKind::Bytes,        90, "shapes",       "Office shapes"},
    {4, "Biff12",                         FormatKind::Bytes,        90, "Excel cells",  "Excel Biff12"},
    {5, "Rich Text Format",               FormatKind::Text8,        80, "RTF",          "Rich text"},
    {6, "HTML Format",                    FormatKind::Text8,        80, "HTML",         "HTML"},
    {7, kPngFormat,                       FormatKind::Png,          60, "image",        "PNG"},
    {8, "XML Spreadsheet",                FormatKind::Bytes,        40, "Excel XML",    "XML Spreadsheet"},
    {9, kEmfFormat,                       FormatKind::Emf,          30, "vector image", "Enhanced metafile"},
};

const FormatSpec* find_format(const std::string& name) {
    for (const auto& f : kFormats)
        if (name == f.name) return &f;
    return nullptr;
}

const FormatSpec* find_format(uint8_t id) {
    for (const auto& f : kFormats)
        if (id == f.id) return &f;
    return nullptr;
}
