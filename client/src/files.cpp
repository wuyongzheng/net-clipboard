#include "files.h"

#include <windows.h>
#include <ole2.h>
#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <set>

#include "log.h"

namespace {

const char kZoneIdentifier[] = "[ZoneTransfer]\r\nZoneId=3\r\n";

uint64_t filetime_u64(const FILETIME& ft) { return ((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime; }

FILETIME u64_filetime(uint64_t v) {
    FILETIME ft;
    ft.dwLowDateTime = (DWORD)v;
    ft.dwHighDateTime = (DWORD)(v >> 32);
    return ft;
}

// Extended-length form, so that paths longer than MAX_PATH work.
std::wstring long_path(const std::wstring& p) {
    if (p.rfind(L"\\\\?\\", 0) == 0) return p;
    if (p.rfind(L"\\\\", 0) == 0) return L"\\\\?\\UNC\\" + p.substr(2);
    return L"\\\\?\\" + p;
}

std::wstring to_backslashes(std::wstring s) {
    std::replace(s.begin(), s.end(), L'/', L'\\');
    return s;
}

std::string to_slashes(const std::wstring& s) {
    std::wstring t = s;
    std::replace(t.begin(), t.end(), L'\\', L'/');
    return to_utf8(t);
}

bool is_dir_link(const WIN32_FIND_DATAW& fd) {
    return (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
           (fd.dwReserved0 == IO_REPARSE_TAG_SYMLINK || fd.dwReserved0 == IO_REPARSE_TAG_MOUNT_POINT);
}

std::string fmt_count(const char* what, size_t i, size_t n) {
    return std::string(what) + " (" + std::to_string(i) + " of " + std::to_string(n) + ")";
}

std::string too_large(uint64_t total) {
    return "the files total " + format_size(total) + "; the limit is " + format_size(kMaxPayloadRaw) +
           " before compression";
}

// ---- copier: real files -------------------------------------------------------

struct Item {
    std::wstring abs;
    std::wstring rel;  // backslash-separated
    bool dir;
    uint64_t size;
    uint64_t mtime;
    uint32_t attrs;
};

bool enumerate(const std::wstring& abs, const std::wstring& rel, const WIN32_FIND_DATAW& fd, std::vector<Item>& items,
               uint64_t& total, std::string* err) {
    if (is_dir_link(fd)) {
        log_info("skipped link \"%s\" (not followed)", to_utf8(rel).c_str());
        return true;
    }
    std::string why;
    if (!valid_relative_path(to_slashes(rel), &why)) {
        if (err) *err = "cannot send \"" + to_utf8(rel) + "\": " + why;
        return false;
    }
    bool dir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    uint64_t size = dir ? 0 : ((uint64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
    items.push_back({abs, rel, dir, size, filetime_u64(fd.ftLastWriteTime),
                     (uint32_t)(fd.dwFileAttributes & FILE_ATTRIBUTE_READONLY)});
    total += size;
    if (total > kMaxPayloadRaw) {
        if (err) *err = too_large(total) + " (or more)";
        return false;
    }
    if (!dir) return true;

    WIN32_FIND_DATAW child;
    HANDLE h = FindFirstFileExW(long_path(abs + L"\\*").c_str(), FindExInfoBasic, &child, FindExSearchNameMatch,
                                nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD e = GetLastError();
        if (e == ERROR_FILE_NOT_FOUND) return true;
        if (err) *err = "cannot list \"" + to_utf8(abs) + "\": " + win_error_message(e);
        return false;
    }
    bool ok = true;
    do {
        if (!wcscmp(child.cFileName, L".") || !wcscmp(child.cFileName, L"..")) continue;
        ok = enumerate(abs + L"\\" + child.cFileName, rel + L"\\" + child.cFileName, child, items, total, err);
    } while (ok && FindNextFileW(h, &child));
    FindClose(h);
    return ok;
}

bool read_file(const std::wstring& path, Bytes& out, std::string* err) {
    HANDLE f = CreateFileW(long_path(path).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (f == INVALID_HANDLE_VALUE) {
        if (err) *err = "cannot open \"" + to_utf8(path) + "\": " + win_error_message(GetLastError());
        return false;
    }
    LARGE_INTEGER size;
    bool ok = GetFileSizeEx(f, &size) != FALSE;
    if (ok && (uint64_t)size.QuadPart > kMaxPayloadRaw) {
        CloseHandle(f);
        if (err) *err = too_large((uint64_t)size.QuadPart);
        return false;
    }
    out.resize(ok ? (size_t)size.QuadPart : 0);
    size_t done = 0;
    while (ok && done < out.size()) {
        DWORD chunk = (DWORD)std::min<size_t>(out.size() - done, 16u << 20), n = 0;
        ok = ReadFile(f, out.data() + done, chunk, &n, nullptr) != FALSE;
        if (ok && n == 0) out.resize(done);  // file shrank
        done += n;
    }
    DWORD e = GetLastError();
    CloseHandle(f);
    if (!ok && err) *err = "cannot read \"" + to_utf8(path) + "\": " + win_error_message(e);
    return ok;
}

std::vector<std::wstring> hdrop_paths(HDROP drop) {
    std::vector<std::wstring> paths;
    UINT n = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
    for (UINT i = 0; i < n; i++) {
        UINT len = DragQueryFileW(drop, i, nullptr, 0);
        std::wstring p(len + 1, L'\0');
        DragQueryFileW(drop, i, p.data(), len + 1);
        p.resize(len);
        paths.push_back(p);
    }
    return paths;
}

// ---- copier: virtual files ------------------------------------------------------

struct VirtualDesc {
    std::wstring name;  // backslash-separated
    bool dir = false;
    bool has_size = false;
    uint64_t size = 0;
    uint64_t mtime = 0;
    uint32_t attrs = 0;
};

template <typename Group, typename Desc>
void parse_descriptors(const void* p, size_t n, std::vector<VirtualDesc>& out, std::wstring (*name)(const Desc&)) {
    if (n < sizeof(UINT)) return;
    const Group* g = (const Group*)p;
    size_t count = std::min<size_t>(g->cItems, (n - offsetof(Group, fgd)) / sizeof(Desc));
    for (size_t i = 0; i < count; i++) {
        const Desc& d = g->fgd[i];
        VirtualDesc v;
        v.name = name(d);
        if (d.dwFlags & FD_ATTRIBUTES) {
            v.dir = (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
            v.attrs = d.dwFileAttributes & FILE_ATTRIBUTE_READONLY;
        }
        if (d.dwFlags & FD_FILESIZE) {
            v.has_size = true;
            v.size = ((uint64_t)d.nFileSizeHigh << 32) | d.nFileSizeLow;
        }
        if (d.dwFlags & FD_WRITESTIME) v.mtime = filetime_u64(d.ftLastWriteTime);
        out.push_back(v);
    }
}

std::wstring desc_name_w(const FILEDESCRIPTORW& d) {
    return std::wstring(d.cFileName, wcsnlen(d.cFileName, MAX_PATH));
}

std::wstring desc_name_a(const FILEDESCRIPTORA& d) {
    int len = (int)strnlen(d.cFileName, MAX_PATH);
    int n = MultiByteToWideChar(CP_ACP, 0, d.cFileName, len, nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_ACP, 0, d.cFileName, len, w.data(), n);
    return w;
}

bool get_descriptors(IDataObject* dobj, std::vector<VirtualDesc>& out) {
    UINT cf_w = RegisterClipboardFormatW(CFSTR_FILEDESCRIPTORW);
    UINT cf_a = RegisterClipboardFormatW(CFSTR_FILEDESCRIPTORA);
    for (UINT cf : {cf_w, cf_a}) {
        FORMATETC fe{(CLIPFORMAT)cf, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        STGMEDIUM m{};
        if (FAILED(dobj->GetData(&fe, &m))) continue;
        bool ok = false;
        if (m.tymed == TYMED_HGLOBAL) {
            const void* p = GlobalLock(m.hGlobal);
            if (p) {
                size_t n = GlobalSize(m.hGlobal);
                if (cf == cf_w)
                    parse_descriptors<FILEGROUPDESCRIPTORW, FILEDESCRIPTORW>(p, n, out, desc_name_w);
                else
                    parse_descriptors<FILEGROUPDESCRIPTORA, FILEDESCRIPTORA>(p, n, out, desc_name_a);
                GlobalUnlock(m.hGlobal);
                ok = true;
            }
        }
        ReleaseStgMedium(&m);
        if (ok) return true;
    }
    return false;
}

// Reads FileContents for item index into out. Returns false with *why if the
// item cannot be read; *skip is set if it is of an unsupported kind.
bool get_contents(IDataObject* dobj, LONG index, const VirtualDesc& d, Bytes& out, bool* skip, std::string* why) {
    UINT cf = RegisterClipboardFormatW(CFSTR_FILECONTENTS);
    FORMATETC fe{(CLIPFORMAT)cf, nullptr, DVASPECT_CONTENT, index, TYMED_HGLOBAL | TYMED_ISTREAM | TYMED_ISTORAGE};
    STGMEDIUM m{};
    HRESULT hr = dobj->GetData(&fe, &m);
    if (FAILED(hr)) {
        char buf[64];
        snprintf(buf, sizeof buf, "FileContents not available (HRESULT 0x%08lx)", (unsigned long)hr);
        *why = buf;
        return false;
    }
    bool ok = false;
    if (m.tymed == TYMED_HGLOBAL) {
        const uint8_t* p = (const uint8_t*)GlobalLock(m.hGlobal);
        if (p) {
            size_t n = GlobalSize(m.hGlobal);
            if (d.has_size && d.size < n) n = (size_t)d.size;  // GlobalSize may include padding
            if (n <= kMaxPayloadRaw) {
                out.assign(p, p + n);
                ok = true;
            } else {
                *why = too_large(n);
            }
            GlobalUnlock(m.hGlobal);
        } else {
            *why = "cannot lock FileContents memory";
        }
    } else if (m.tymed == TYMED_ISTREAM) {
        IStream* s = m.pstm;
        LARGE_INTEGER zero{};
        s->Seek(zero, STREAM_SEEK_SET, nullptr);  // some sources hand out streams not at the start
        out.clear();
        uint8_t buf[65536];
        ok = true;
        for (;;) {
            ULONG n = 0;
            hr = s->Read(buf, sizeof buf, &n);
            if (FAILED(hr)) {
                char b[64];
                snprintf(b, sizeof b, "stream read failed (HRESULT 0x%08lx)", (unsigned long)hr);
                *why = b;
                ok = false;
                break;
            }
            if (n == 0) break;
            if (out.size() + n > kMaxPayloadRaw) {
                *why = too_large(out.size() + n) + " (or more)";
                ok = false;
                break;
            }
            out.insert(out.end(), buf, buf + n);
        }
    } else {
        // TYMED_ISTORAGE: e.g. Outlook messages dragged out as .msg files.
        *skip = true;
        *why = "offered only as a structured storage (not supported)";
    }
    ReleaseStgMedium(&m);
    return ok;
}

bool read_virtual_files(Payload& p, const StatusFn& status, std::string* err) {
    IDataObject* dobj = nullptr;
    HRESULT hr = OleGetClipboard(&dobj);
    if (FAILED(hr) || !dobj) {
        char buf[64];
        snprintf(buf, sizeof buf, "OleGetClipboard failed (HRESULT 0x%08lx)", (unsigned long)hr);
        if (err) *err = buf;
        return false;
    }
    std::vector<VirtualDesc> descs;
    if (!get_descriptors(dobj, descs)) {
        dobj->Release();
        log_info("virtual files: descriptor not available");
        return true;
    }
    log_info("virtual files: %lu item(s)", (unsigned long)descs.size());
    bool ok = true;
    uint64_t total = 0;
    for (size_t i = 0; i < descs.size() && ok; i++) {
        const VirtualDesc& d = descs[i];
        std::string rel = to_slashes(d.name), why;
        if (!valid_relative_path(rel, &why)) {
            if (err) *err = "cannot send \"" + rel + "\": " + why;
            ok = false;
            break;
        }
        Entry e;
        e.name = rel;
        e.mtime = d.mtime;
        e.attrs = d.attrs;
        if (d.dir) {
            e.kind = EntryKind::Directory;
            p.entries.push_back(std::move(e));
            continue;
        }
        if (status) status(fmt_count("Reading files", i + 1, descs.size()));
        e.kind = EntryKind::File;
        bool skip = false;
        DWORD start = GetTickCount();
        if (!get_contents(dobj, (LONG)i, d, e.data, &skip, &why)) {
            if (skip) {
                log_info("virtual file \"%s\" skipped: %s", rel.c_str(), why.c_str());
                continue;
            }
            if (err) *err = "cannot read \"" + rel + "\": " + why;
            ok = false;
            break;
        }
        log_info("read virtual file \"%s\": %s in %lu ms", rel.c_str(), format_size(e.data.size()).c_str(),
                 (unsigned long)(GetTickCount() - start));
        total += e.data.size();
        if (total > kMaxPayloadRaw) {
            if (err) *err = too_large(total) + " (or more)";
            ok = false;
            break;
        }
        p.entries.push_back(std::move(e));
    }
    dobj->Release();
    return ok;
}

// ---- paster ---------------------------------------------------------------------

void delete_tree(const std::wstring& path, bool is_dir, bool is_link) {
    std::wstring lp = long_path(path);
    if (is_dir && !is_link) {
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileExW(long_path(path + L"\\*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch,
                                    nullptr, 0);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
                delete_tree(path + L"\\" + fd.cFileName, (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0,
                            (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0);
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
    }
    SetFileAttributesW(lp.c_str(), FILE_ATTRIBUTE_NORMAL);
    BOOL ok = is_dir ? RemoveDirectoryW(lp.c_str()) : DeleteFileW(lp.c_str());
    if (!ok) log_error("cannot delete \"%s\": %s", to_utf8(path).c_str(), win_error_message(GetLastError()).c_str());
}

bool make_dir(const std::wstring& path, std::string* err) {
    if (CreateDirectoryW(long_path(path).c_str(), nullptr)) return true;
    DWORD e = GetLastError();
    if (e == ERROR_ALREADY_EXISTS) {
        DWORD a = GetFileAttributesW(long_path(path).c_str());
        if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY)) return true;
    }
    if (err) *err = "cannot create folder \"" + to_utf8(path) + "\": " + win_error_message(e);
    return false;
}

// Creates base\rel's parent folders (rel is backslash-separated).
bool make_parents(const std::wstring& base, const std::wstring& rel, std::string* err) {
    for (size_t pos = rel.find(L'\\'); pos != std::wstring::npos; pos = rel.find(L'\\', pos + 1))
        if (!make_dir(base + rel.substr(0, pos), err)) return false;
    return true;
}

bool write_file(const std::wstring& path, const Entry& e, bool* zone_ok, std::string* err) {
    HANDLE f = CreateFileW(long_path(path).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                           nullptr);
    if (f == INVALID_HANDLE_VALUE) {
        if (err) *err = "cannot create \"" + to_utf8(path) + "\": " + win_error_message(GetLastError());
        return false;
    }
    bool ok = true;
    size_t done = 0;
    while (ok && done < e.data.size()) {
        DWORD chunk = (DWORD)std::min<size_t>(e.data.size() - done, 16u << 20), n = 0;
        ok = WriteFile(f, e.data.data() + done, chunk, &n, nullptr) != FALSE;
        done += n;
    }
    DWORD werr = GetLastError();
    if (ok && e.mtime) {
        FILETIME ft = u64_filetime(e.mtime);
        SetFileTime(f, nullptr, nullptr, &ft);
    }
    CloseHandle(f);
    if (!ok) {
        if (err) *err = "cannot write \"" + to_utf8(path) + "\": " + win_error_message(werr);
        return false;
    }
    // Mark of the Web: like a browser download.
    HANDLE z = CreateFileW(long_path(path + L":Zone.Identifier").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD n = 0;
    bool zok = z != INVALID_HANDLE_VALUE &&
               WriteFile(z, kZoneIdentifier, (DWORD)strlen(kZoneIdentifier), &n, nullptr);
    if (z != INVALID_HANDLE_VALUE) CloseHandle(z);
    if (!zok && *zone_ok) {
        log_error("cannot mark \"%s\" as downloaded from the Internet: %s", to_utf8(path).c_str(),
                  win_error_message(GetLastError()).c_str());
        *zone_ok = false;  // log once
    }
    if (e.attrs & FILE_ATTRIBUTE_READONLY) SetFileAttributesW(long_path(path).c_str(), FILE_ATTRIBUTE_READONLY);
    return true;
}

std::wstring lower(std::wstring s) {
    if (!s.empty()) CharLowerBuffW(s.data(), (DWORD)s.size());
    return s;
}

}  // namespace

bool valid_relative_path(const std::string& path, std::string* why) {
    auto fail = [&](const std::string& m) {
        if (why) *why = m;
        return false;
    };
    if (path.empty()) return fail("empty name");
    std::wstring w = from_utf8(path);
    if (w.size() > 30000) return fail("path too long");
    size_t start = 0;
    for (;;) {
        size_t end = w.find(L'/', start);
        std::wstring c = w.substr(start, end == std::wstring::npos ? std::wstring::npos : end - start);
        if (c.empty()) return fail("empty path component");
        if (c == L"." || c == L"..") return fail("\".\" or \"..\" in path");
        if (c.size() > 255) return fail("name longer than 255 characters");
        for (wchar_t ch : c)
            if (ch < 0x20 || wcschr(L"<>:\"\\|?*", ch)) return fail("invalid character in name");
        if (c.back() == L' ' || c.back() == L'.') return fail("name ends with a space or dot");
        std::wstring base = c.substr(0, c.find(L'.'));
        while (!base.empty() && base.back() == L' ') base.pop_back();
        base = lower(base);
        static const wchar_t* reserved[] = {L"con", L"prn", L"aux", L"nul"};
        for (const wchar_t* r : reserved)
            if (base == r) return fail("reserved device name");
        if (base.size() == 4 && (base.compare(0, 3, L"com") == 0 || base.compare(0, 3, L"lpt") == 0) &&
            base[3] >= L'0' && base[3] <= L'9')
            return fail("reserved device name");
        if (end == std::wstring::npos) break;
        start = end + 1;
    }
    return true;
}

bool add_paths(const std::vector<std::wstring>& paths, Payload& p, const StatusFn& status, std::string* err) {
    std::vector<Item> items;
    uint64_t total = 0;
    for (const auto& path : paths) {
        std::wstring abs = path;
        while (abs.size() > 3 && abs.back() == L'\\') abs.pop_back();
        size_t slash = abs.find_last_of(L'\\');
        std::wstring name = slash == std::wstring::npos ? abs : abs.substr(slash + 1);
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileExW(long_path(abs).c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, 0);
        if (h == INVALID_HANDLE_VALUE) {
            if (err) *err = "cannot read \"" + to_utf8(path) + "\": " + win_error_message(GetLastError());
            return false;
        }
        FindClose(h);
        if (!enumerate(abs, name, fd, items, total, err)) return false;
    }
    size_t files = 0;
    for (const auto& it : items) files += !it.dir;
    log_info("files: %lu file(s), %lu folder(s), %s", (unsigned long)files, (unsigned long)(items.size() - files), format_size(total).c_str());
    size_t done = 0;
    for (const auto& it : items) {
        Entry e;
        e.kind = it.dir ? EntryKind::Directory : EntryKind::File;
        e.name = to_slashes(it.rel);
        e.mtime = it.mtime;
        e.attrs = it.attrs;
        if (!it.dir) {
            if (status) status(fmt_count("Reading files", ++done, files));
            if (!read_file(it.abs, e.data, err)) return false;
        }
        p.entries.push_back(std::move(e));
    }
    if (p.file_size() > kMaxPayloadRaw) {  // files grew while reading
        if (err) *err = too_large(p.file_size());
        return false;
    }
    return true;
}

bool read_clipboard_files(Payload& p, const StatusFn& status, std::string* err) {
    UINT cf_w = RegisterClipboardFormatW(CFSTR_FILEDESCRIPTORW);
    UINT cf_a = RegisterClipboardFormatW(CFSTR_FILEDESCRIPTORA);
    bool has_drop = false, has_virtual = false;
    std::vector<std::wstring> paths;
    bool opened = false;
    for (int i = 0; i < 20 && !(opened = OpenClipboard(nullptr) != FALSE); i++) Sleep(25);
    if (!opened) {
        if (err) *err = "cannot open clipboard (in use by another program): " + win_error_message(GetLastError());
        return false;
    }
    has_drop = IsClipboardFormatAvailable(CF_HDROP) != FALSE;
    has_virtual = IsClipboardFormatAvailable(cf_w) || IsClipboardFormatAvailable(cf_a);
    if (has_drop) {
        HDROP drop = (HDROP)GetClipboardData(CF_HDROP);
        if (drop) paths = hdrop_paths(drop);
    }
    CloseClipboard();
    if (has_drop) {
        if (paths.empty()) {
            if (err) *err = "cannot read the list of copied files";
            return false;
        }
        log_info("files on the clipboard: %lu item(s)", (unsigned long)paths.size());
        return add_paths(paths, p, status, err);
    }
    if (has_virtual) return read_virtual_files(p, status, err);
    return true;
}

std::wstring staging_root() {
    wchar_t buf[MAX_PATH + 1];
    DWORD n = GetTempPathW(MAX_PATH + 1, buf);
    std::wstring t = n ? std::wstring(buf, n) : exe_dir();
    if (t.back() != L'\\') t += L'\\';
    return t + L"net-clipboard\\";
}

void clean_staging(const std::wstring& root) {
    std::wstring dir = root;
    while (!dir.empty() && dir.back() == L'\\') dir.pop_back();
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileExW(long_path(dir + L"\\*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, 0);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        delete_tree(dir + L"\\" + fd.cFileName, (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0,
                    (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

bool stage_files(const Payload& p, const std::wstring& root, std::vector<std::wstring>* top,
                 const StatusFn& status, std::string* err) {
    top->clear();
    clean_staging(root);
    if (!p.has_files()) return true;
    size_t files = 0;
    for (const auto& e : p.entries) {
        if (e.kind == EntryKind::ClipboardFormat) continue;
        std::string why;
        if (!valid_relative_path(e.name, &why)) {
            if (err) *err = "the clip contains an invalid file name \"" + e.name + "\": " + why;
            return false;
        }
        files += e.kind == EntryKind::File;
    }
    std::wstring base = root;
    while (base.size() > 1 && base.back() == L'\\') base.pop_back();
    if (!make_dir(base, err)) return false;
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t name[64];
    swprintf(name, 64, L"%04d%02d%02d-%02d%02d%02d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    std::wstring dir = base + L"\\" + name;
    for (int i = 2; !CreateDirectoryW(long_path(dir).c_str(), nullptr); i++) {
        if (GetLastError() != ERROR_ALREADY_EXISTS || i > 100) {
            if (err) *err = "cannot create folder \"" + to_utf8(dir) + "\": " + win_error_message(GetLastError());
            return false;
        }
        dir = base + L"\\" + name + L"-" + std::to_wstring(i);
    }
    dir += L"\\";

    bool zone_ok = true;
    size_t done = 0;
    std::set<std::wstring> seen_top;
    for (const auto& e : p.entries) {
        if (e.kind == EntryKind::ClipboardFormat) continue;
        std::wstring rel = to_backslashes(from_utf8(e.name));
        if (!make_parents(dir, rel, err)) return false;
        if (e.kind == EntryKind::Directory) {
            if (!make_dir(dir + rel, err)) return false;
        } else {
            if (status) status(fmt_count("Writing files", ++done, files));
            if (!write_file(dir + rel, e, &zone_ok, err)) return false;
        }
        std::wstring first = rel.substr(0, rel.find(L'\\'));
        if (seen_top.insert(lower(first)).second) top->push_back(dir + first);
    }
    log_info("wrote %lu file(s) to %s", (unsigned long)files, to_utf8(dir).c_str());
    return true;
}
