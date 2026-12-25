#include "formats.h"

#include <windows.h>

// Office offers each copy in many formats; the receiving app picks the best
// one it understands and offers its usual paste options (keep source
// formatting, use destination theme, picture, ...). Formats that refer back
// to the source process or file (Embed Source, Link Source, Object
// Descriptor, Ole Private Data, DataObject, "... Internal ...") are not
// transferred: they cannot work on another PC.
static const FormatSpec kFormats[] = {
    {kTextFormat, CF_UNICODETEXT, FormatKind::UnicodeText, 100, "text"},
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

static std::string count_of(size_t n, const char* one, const char* many) {
    return std::to_string(n) + " " + (n == 1 ? one : many);
}

std::string describe(const Payload& payload) {
    std::string s, first_file;
    size_t files = 0, dirs = 0;
    for (const auto& e : payload.entries) {
        if (e.kind == EntryKind::File) {
            if (files++ == 0) first_file = e.name.substr(e.name.rfind('/') + 1);
            continue;
        }
        if (e.kind == EntryKind::Directory) {
            dirs++;
            continue;
        }
        if (!s.empty()) s += ", ";
        const FormatSpec* f = find_format(e.name);
        s += f ? f->friendly : e.name;
    }
    std::string f;
    if (files == 1 && dirs == 0)
        f = "\"" + first_file + "\"";
    else if (files || dirs)
        f = count_of(files, "file", "files") + (dirs ? ", " + count_of(dirs, "folder", "folders") : "");
    if (!f.empty()) s = s.empty() ? f : f + ", " + s;
    if (s.empty()) s = "nothing";
    return s + " (" + format_size(payload.data_size()) + ")";
}

bool fit_payload(Payload& p, size_t limit, Bytes& out, std::vector<std::string>* dropped) {
    for (;;) {
        out = serialize_payload(p);
        if (!out.empty() && out.size() <= limit) return true;
        if (p.entries.size() <= 1) return false;
        // Drop the lowest-priority format; among equals, the last one.
        size_t victim = p.entries.size();
        int lowest = 1 << 30;
        for (size_t i = 0; i < p.entries.size(); i++) {
            if (p.entries[i].kind != EntryKind::ClipboardFormat) continue;
            const FormatSpec* f = find_format(p.entries[i].name);
            int prio = f ? f->priority : 0;
            if (prio <= lowest) {
                lowest = prio;
                victim = i;
            }
        }
        if (victim == p.entries.size()) return false;  // only files left
        if (dropped) dropped->push_back(p.entries[victim].name);
        p.entries.erase(p.entries.begin() + victim);
    }
}
