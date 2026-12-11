#include "formats.h"

#include <windows.h>

// Office offers each copy in many formats; the receiving app picks the best
// one it understands and offers its usual paste options (keep source
// formatting, use destination theme, picture, ...). Formats that refer back
// to the source process or file (Embed Source, Link Source, Object
// Descriptor, Ole Private Data, DataObject, "... Internal ...") are not
// transferred: they cannot work on another PC.
static const FormatSpec kFormats[] = {
    {"CF_UNICODETEXT", CF_UNICODETEXT, FormatKind::UnicodeText, 100, "text"},
    // PowerPoint slides: a self-contained presentation package.
    {"PowerPoint 14.0 Slides Package", 0, FormatKind::Bytes, 95, "slides"},
    // Office drawing objects (PowerPoint/Word/Excel shapes, charts, SmartArt):
    // a self-contained DrawingML package.
    {"Art::GVML ClipFormat", 0, FormatKind::Bytes, 90, "shapes"},
    // Excel cells: binary workbook fragment (values, formulas, formatting).
    {"Biff12", 0, FormatKind::Bytes, 90, "Excel cells"},
    {"Rich Text Format", 0, FormatKind::Text8, 80, "RTF"},
    {"HTML Format", 0, FormatKind::Text8, 80, "HTML"},
    {"PNG", 0, FormatKind::Png, 60, "image"},
    // Excel cells as XML, the fallback Excel uses between versions.
    {"XML Spreadsheet", 0, FormatKind::Bytes, 40, "Excel XML"},
    {"CF_ENHMETAFILE", CF_ENHMETAFILE, FormatKind::Emf, 30, "vector image"},
};

const FormatSpec* find_format(const std::string& name) {
    for (const auto& f : kFormats)
        if (name == f.name) return &f;
    return nullptr;
}

size_t format_count() { return sizeof kFormats / sizeof kFormats[0]; }

const FormatSpec& format_at(size_t i) { return kFormats[i]; }
