#include "clipboard.h"

#include <cstring>

#include "image.h"
#include "log.h"

namespace {

const char kText[] = "CF_UNICODETEXT";
const char kHtml[] = "HTML Format";
const char kRtf[] = "Rich Text Format";
const char kPng[] = "PNG";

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
        {CF_UNICODETEXT, "CF_UNICODETEXT"},
        {CF_ENHMETAFILE, "CF_ENHMETAFILE"},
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

// GlobalSize may include padding after the terminator; cut it off.
void trim_after_nul(Bytes& b, size_t unit) {
    for (size_t i = 0; i + unit <= b.size(); i += unit) {
        bool zero = true;
        for (size_t j = 0; j < unit; j++) zero &= b[i + j] == 0;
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
        has_png |= n == kPng;
    }

    bool have_image = false;
    for (UINT f : formats) {
        std::string n = format_name(f);
        Entry e;
        if (f == CF_UNICODETEXT) {
            e.name = kText;
            if (!get_bytes(f, e.data)) continue;
            trim_after_nul(e.data, 2);
        } else if (n == kHtml || n == kRtf) {
            e.name = n;
            if (!get_bytes(f, e.data)) continue;
            trim_after_nul(e.data, 1);
        } else if (n == kPng && !have_image) {
            e.name = kPng;
            if (!get_bytes(f, e.data)) continue;
            have_image = true;
        } else if (f == CF_DIB && !has_png && !have_image) {
            Bytes dib;
            if (!get_bytes(f, dib)) continue;
            std::string ierr;
            if (!dib_to_png(dib, e.data, &ierr)) {
                log_error("cannot convert CF_DIB (%s) to PNG: %s", format_size(dib.size()).c_str(), ierr.c_str());
                continue;
            }
            log_info("converted CF_DIB (%s) to PNG (%s)", format_size(dib.size()).c_str(),
                     format_size(e.data.size()).c_str());
            e.name = kPng;
            have_image = true;
        } else {
            continue;
        }
        if (!e.data.empty()) out.entries.push_back(std::move(e));
    }
    CloseClipboard();
    return true;
}

bool write_clipboard(HWND owner, const Payload& p, std::string* err) {
    if (!open_clipboard(owner, err)) return false;
    if (!EmptyClipboard()) {
        if (err) *err = "EmptyClipboard: " + win_error_message(GetLastError());
        CloseClipboard();
        return false;
    }
    int set = 0;
    for (const auto& e : p.entries) {
        if (e.kind != EntryKind::ClipboardFormat) continue;
        bool ok = false;
        if (e.name == kText) {
            ok = set_bytes(CF_UNICODETEXT, e.data);
        } else if (e.name == kHtml || e.name == kRtf) {
            ok = set_bytes(RegisterClipboardFormatW(from_utf8(e.name).c_str()), e.data);
        } else if (e.name == kPng) {
            Bytes dib;
            std::string ierr;
            if (png_to_dib(e.data, dib, &ierr))
                ok = set_bytes(CF_DIB, dib);
            else
                log_error("cannot convert PNG to CF_DIB: %s", ierr.c_str());
            ok = set_bytes(RegisterClipboardFormatW(L"PNG"), e.data) || ok;
        } else {
            log_info("skipping unsupported format \"%s\"", e.name.c_str());
            continue;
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
    return true;
}
