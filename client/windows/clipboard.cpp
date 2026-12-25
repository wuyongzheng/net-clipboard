#include "clipboard.h"

#include <shlobj.h>
#include <oleidl.h>

#include <cstring>

#include "clipboard_formats.h"
#include "text.h"
#include "image.h"
#include "log.h"

namespace {

std::string format_name(UINT f) {
    static const struct {
        UINT id;
        const char* name;
    } std_names[] = {
        {CF_TEXT, "CF_TEXT"},
        {CF_BITMAP, "CF_BITMAP"},
        {CF_METAFILEPICT, "CF_METAFILEPICT"},
        {CF_SYLK, "CF_SYLK"},
        {CF_DIF, "CF_DIF"},
        {CF_TIFF, "CF_TIFF"},
        {CF_OEMTEXT, "CF_OEMTEXT"},
        {CF_DIB, "CF_DIB"},
        {CF_PALETTE, "CF_PALETTE"},
        {CF_PENDATA, "CF_PENDATA"},
        {CF_RIFF, "CF_RIFF"},
        {CF_WAVE, "CF_WAVE"},
        {CF_UNICODETEXT, kTextFormat},
        {CF_ENHMETAFILE, kEmfFormat},
        {CF_HDROP, "CF_HDROP"},
        {CF_LOCALE, "CF_LOCALE"},
        {CF_DIBV5, "CF_DIBV5"},
    };
    for (const auto& s : std_names)
        if (s.id == f) return s.name;
    wchar_t buf[256];
    int n = GetClipboardFormatNameW(f, buf, 256);
    if (n > 0) return to_utf8(std::wstring(buf, n));
    return "#" + std::to_string(f);
}

UINT format_id(const FormatSpec& s) {
    if (s.kind == FormatKind::UnicodeText) return CF_UNICODETEXT;
    if (s.kind == FormatKind::Emf) return CF_ENHMETAFILE;
    return RegisterClipboardFormatW(from_utf8(s.name).c_str());
}

// OpenClipboard fails while another program has it open; retry briefly.
bool open_clipboard(HWND owner, std::string* err) {
    for (int i = 0; i < 20; i++) {
        if (OpenClipboard(owner)) return true;
        Sleep(25);
    }
    if (err) *err = "cannot open clipboard (in use by another program): " + win_error_message(GetLastError());
    return false;
}

bool get_bytes(UINT f, Bytes& out) {
    HANDLE h = GetClipboardData(f);
    if (!h) return false;
    SIZE_T n = GlobalSize(h);
    const uint8_t* p = (const uint8_t*)GlobalLock(h);
    if (!p) return false;
    out.assign(p, p + n);
    GlobalUnlock(h);
    return true;
}

bool get_emf(Bytes& out) {
    HENHMETAFILE h = (HENHMETAFILE)GetClipboardData(CF_ENHMETAFILE);
    if (!h) return false;
    UINT n = GetEnhMetaFileBits(h, 0, nullptr);
    if (n == 0) return false;
    out.resize(n);
    return GetEnhMetaFileBits(h, n, out.data()) == n;
}

// GlobalSize may include padding after the terminator; cut it off.
void trim_after_nul(Bytes& b, size_t unit) {
    for (size_t i = 0; i + unit <= b.size(); i += unit) {
        bool zero = true;
        for (size_t j = 0; j < unit; j++) zero = zero && b[i + j] == 0;
        if (zero) {
            b.resize(i + unit);
            return;
        }
    }
}

bool set_bytes(UINT f, const Bytes& data) {
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, data.size() ? data.size() : 1);
    if (!h) return false;
    void* p = GlobalLock(h);
    if (!p) {
        GlobalFree(h);
        return false;
    }
    if (!data.empty()) memcpy(p, data.data(), data.size());
    GlobalUnlock(h);
    if (!SetClipboardData(f, h)) {
        GlobalFree(h);
        return false;
    }
    return true;
}

bool set_emf(const Bytes& data) {
    HENHMETAFILE h = SetEnhMetaFileBits((UINT)data.size(), data.data());
    if (!h) return false;
    if (!SetClipboardData(CF_ENHMETAFILE, h)) {
        DeleteEnhMetaFile(h);
        return false;
    }
    return true;
}

}  // namespace

bool read_clipboard(HWND owner, Payload& out, std::string* seen, std::string* err) {
    if (!open_clipboard(owner, err)) return false;
    std::vector<UINT> formats;
    for (UINT f = EnumClipboardFormats(0); f; f = EnumClipboardFormats(f)) formats.push_back(f);
    bool has_png = false;
    if (seen) seen->clear();
    for (UINT f : formats) {
        std::string n = format_name(f);
        if (seen) *seen += (seen->empty() ? "" : ", ") + n;
        has_png = has_png || n == kPngFormat;
    }

    // Formats are read in the source's order, which is its order of preference.
    bool have_image = false;
    for (UINT f : formats) {
        std::string n = format_name(f);
        const FormatSpec* spec = find_format(n);
        bool dib_as_png = f == CF_DIB && !has_png;
        if (!spec && !dib_as_png) continue;
        DWORD start = GetTickCount();
        Entry e;
        bool ok = false;
        if (dib_as_png) {
            if (have_image) continue;
            Bytes dib;
            std::string ierr;
            ok = get_bytes(f, dib);
            if (ok && !dib_to_png(dib, e.data, &ierr)) {
                log_error("cannot convert CF_DIB (%s) to PNG: %s", format_size(dib.size()).c_str(), ierr.c_str());
                continue;
            }
            e.name = kPngFormat;
        } else {
            e.name = spec->name;
            switch (spec->kind) {
                case FormatKind::UnicodeText:
                    ok = get_bytes(f, e.data);
                    trim_after_nul(e.data, 2);
                    break;
                case FormatKind::Text8:
                    ok = get_bytes(f, e.data);
                    trim_after_nul(e.data, 1);
                    break;
                case FormatKind::Bytes: ok = get_bytes(f, e.data); break;
                case FormatKind::Png:
                    if (have_image) continue;
                    ok = get_bytes(f, e.data);
                    break;
                case FormatKind::Emf: ok = get_emf(e.data); break;
            }
        }
        DWORD ms = GetTickCount() - start;
        if (!ok || e.data.empty()) {
            log_error("cannot read clipboard format \"%s\" (%lu ms): %s", n.c_str(), (unsigned long)ms,
                      win_error_message(GetLastError()).c_str());
            continue;
        }
        log_info("read \"%s\"%s: %s in %lu ms", n.c_str(), dib_as_png ? " as PNG" : "",
                 format_size(e.data.size()).c_str(), (unsigned long)ms);
        if (e.name == kPngFormat) have_image = true;
        out.entries.push_back(std::move(e));
    }
    CloseClipboard();
    return true;
}

namespace {

// CF_HDROP: a DROPFILES header followed by NUL-terminated wide paths and a
// final NUL.
bool set_drop_files(const std::vector<std::wstring>& files) {
    Bytes b(sizeof(DROPFILES));
    DROPFILES df{};
    df.pFiles = sizeof(DROPFILES);
    df.fWide = TRUE;
    memcpy(b.data(), &df, sizeof df);
    for (const auto& f : files) {
        const uint8_t* p = (const uint8_t*)f.c_str();
        b.insert(b.end(), p, p + (f.size() + 1) * sizeof(wchar_t));
    }
    b.insert(b.end(), sizeof(wchar_t), 0);
    if (!set_bytes(CF_HDROP, b)) return false;
    DWORD effect = DROPEFFECT_COPY;
    Bytes e((const uint8_t*)&effect, (const uint8_t*)&effect + sizeof effect);
    if (!set_bytes(RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT), e))
        log_error("cannot set \"Preferred DropEffect\": %s", win_error_message(GetLastError()).c_str());
    return true;
}

}  // namespace

bool write_clipboard(HWND owner, const Payload& p, const std::vector<std::wstring>& files, std::string* err) {
    if (!open_clipboard(owner, err)) return false;
    if (!EmptyClipboard()) {
        if (err) *err = "EmptyClipboard: " + win_error_message(GetLastError());
        CloseClipboard();
        return false;
    }
    int set = 0;
    if (!files.empty()) {
        if (set_drop_files(files))
            set++;
        else
            log_error("cannot set CF_HDROP: %s", win_error_message(GetLastError()).c_str());
    }
    for (const auto& e : p.entries) {
        if (e.kind != EntryKind::ClipboardFormat) continue;
        const FormatSpec* spec = find_format(e.name);
        if (!spec) {
            log_info("skipping unsupported format \"%s\"", e.name.c_str());
            continue;
        }
        bool ok = false;
        switch (spec->kind) {
            case FormatKind::UnicodeText:
            case FormatKind::Text8:
            case FormatKind::Bytes: ok = set_bytes(format_id(*spec), e.data); break;
            case FormatKind::Emf: ok = set_emf(e.data); break;
            case FormatKind::Png: {
                Bytes dib;
                std::string ierr;
                if (png_to_dib(e.data, dib, &ierr))
                    ok = set_bytes(CF_DIB, dib);
                else
                    log_error("cannot convert PNG to CF_DIB: %s", ierr.c_str());
                ok = set_bytes(format_id(*spec), e.data) || ok;
                break;
            }
        }
        if (ok)
            set++;
        else
            log_error("cannot set clipboard format \"%s\": %s", e.name.c_str(),
                      win_error_message(GetLastError()).c_str());
    }
    CloseClipboard();
    if (set == 0) {
        if (err) *err = "no clipboard format could be set";
        return false;
    }
    log_info("clipboard set: %d format(s)", set);
    return true;
}

bool prepare_clipboard(Payload& p, std::string* err) {
    for (auto& e : p.entries) {
        if (e.kind != EntryKind::ByteString) continue;
        Bytes text;
        if (!encode_text(std::string(e.data.begin(), e.data.end()), text)) {
            if (err) *err = "Cannot paste binary data as Windows text. Send it as a file instead.";
            return false;
        }
        e.kind = EntryKind::ClipboardFormat;
        e.name = kTextFormat;
        e.data = std::move(text);
    }
    return true;
}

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
