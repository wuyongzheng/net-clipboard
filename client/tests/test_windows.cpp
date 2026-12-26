// Unit tests for the client's platform-independent logic and Windows crypto,
// run under wine or Windows:
//
//   tests.exe                 unit tests (paster-mode upload guard included)
//   tests.exe --e2e <host:port> <log> [<intercept host:port>]
//       round trips through a running server, direct and with it as manual
//       proxy; optionally checks that an intercepting server is detected
#include <windows.h>
#include <objbase.h>
#include <ole2.h>
#include <shlobj.h>

#include <cstdio>
#include <cstring>

#include "config.h"
#include "crypto_win.h"
#include "hotkey.h"
#include "image.h"
#include "log.h"
#include "net.h"
#include "payload.h"
#include "clipboard.h"
#include "compress.h"
#include "files.h"
#include "clipboard_formats.h"
#include "test_common.h"
#include "jobs.h"

static int g_failed = 0, g_checks = 0;

#define CHECK(cond)                                                    \
    do {                                                               \
        g_checks++;                                                    \
        if (!(cond)) {                                                 \
            g_failed++;                                                \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);     \
        }                                                              \
    } while (0)

static Bytes B(const char* s) { return Bytes(s, s + strlen(s)); }

static void test_hex() {
    Bytes b{0x00, 0x7f, 0xff, 0xa5}, out;
    CHECK(hex_encode(b) == "007fffa5");
    CHECK(hex_decode("007FFFa5", out) && out == b);
    CHECK(!hex_decode("abc", out));
    CHECK(!hex_decode("zz", out));
}

static void test_pbkdf2_hmac() {
    Bytes out;
    CHECK(pbkdf2_sha256(B("password"), B("salt"), 1, 32, out));
    CHECK(hex_encode(out) == "120fb6cffcf8b32c43e7225256c4f837a86548c92ccc35480805987cb70be17b");
    CHECK(pbkdf2_sha256(B("password"), B("salt"), 4096, 32, out));
    CHECK(hex_encode(out) == "c5e478d59288c841aa530db6845c4c8d962893a001ce4e11a4963873aa98134a");
    // RFC 4231 test case 2.
    CHECK(hmac_sha256(B("Jefe"), B("what do ya want for nothing?"), out));
    CHECK(hex_encode(out) == "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
}

static void test_derive_and_encrypt() {
    Keys a, a2, b;
    std::string err;
    CHECK(derive_keys(L" 测试 pässword ", a, &err));
    CHECK(derive_keys(L" 测试 pässword ", a2, &err));
    CHECK(derive_keys(L"测试 pässword", b, &err));
    CHECK(hex_encode(a.id) == "11b2c9ca004ed6003bd2250e8687af74e71c788d353fef1e0e254badc078df2a");
    CHECK(hex_encode(a.key) == "7bba120bb5d8aa00f3639ca1c693a234e501ef895c5078a56fc008afe3cc5ce0");
    CHECK(a.id == a2.id && a.key == a2.key);
    CHECK(a.id != b.id && a.key != b.key);
    CHECK(a.id != a.key);


    Bytes plain = B("hello clipboard"), blob, out;
    CHECK(encrypt_blob(a, serialize_info({}, plain.size()), plain, blob, &err));
    CHECK(blob.size() == 8 + serialize_info({}, 0).size() + 2 * kSectionOverhead + plain.size());
    CHECK(decrypt_blob(a, blob, out, &err) && out == plain);
    Bytes blob2;
    CHECK(encrypt_blob(a, serialize_info({}, plain.size()), plain, blob2, &err) && blob2 != blob);  // random nonce

    CHECK(!decrypt_blob(b, blob, out, &err));  // wrong keys
    Keys moved = a;
    moved.id = b.id;  // same key, different slot: AAD mismatch
    CHECK(!decrypt_blob(moved, blob, out, &err));
    Bytes tampered = blob;
    tampered[20] ^= 1;
    CHECK(!decrypt_blob(a, tampered, out, &err));
    tampered = blob;
    tampered.back() ^= 1;
    CHECK(!decrypt_blob(a, tampered, out, &err));
    CHECK(!decrypt_blob(a, Bytes(10), out, &err));

    Bytes empty;
    CHECK(encrypt_blob(a, serialize_info({}, 0), empty, blob, &err) && decrypt_blob(a, blob, out, &err) && out.empty());
}

static void test_payload() {
    Payload p;
    p.created_unix_ms = 1765000000123ULL;
    p.host = "INTERNET-PC";
    p.entries.push_back({EntryKind::ClipboardFormat, "CF_UNICODETEXT", Bytes{'h', 0, 'i', 0, 0, 0}});
    p.entries.push_back({EntryKind::ClipboardFormat, "HTML Format", B("Version:0.9")});
    p.entries.push_back({EntryKind::ClipboardFormat, "PNG", Bytes(2000, 7)});
    Bytes s = serialize_payload(p);
    Payload q;
    CHECK(parse_payload(s, q));
    CHECK(q.created_unix_ms == p.created_unix_ms && q.host == p.host && q.entries.size() == 3);
    for (size_t i = 0; i < 3 && i < q.entries.size(); i++)
        CHECK(q.entries[i].name == p.entries[i].name && q.entries[i].data == p.entries[i].data);
    CHECK(describe(p) == "text, HTML, image (2.0 KB)");

    Bytes stored = serialize_payload(p, false);
    CHECK(parse_payload(stored, q) && q.entries.size() == 3 && q.entries[2].data == p.entries[2].data);
    for (const Bytes* v : {&s, &stored}) {
        Bytes trunc(v->begin(), v->end() - 1);
        CHECK(!parse_payload(trunc, q));
        Bytes bad = *v;
        bad[0] = 'X';
        CHECK(!parse_payload(bad, q));
    }
    Bytes extra = stored;
    extra.push_back(0);
    CHECK(!parse_payload(extra, q));

    // Files and folders keep their metadata.
    Payload f;
    f.entries.push_back({EntryKind::Directory, "photos", {}, 0, 0});
    f.entries.push_back({EntryKind::File, "photos/a.jpg", Bytes(1500, 1), 0x01d9000000000001ULL, 0});
    f.entries.push_back({EntryKind::File, "readme.txt", B("hi"), 0x01d9000000000002ULL, FILE_ATTRIBUTE_READONLY});
    CHECK(parse_payload(serialize_payload(f), q) && q.entries.size() == 3);
    for (size_t i = 0; i < 3 && i < q.entries.size(); i++)
        CHECK(q.entries[i].kind == f.entries[i].kind && q.entries[i].name == f.entries[i].name &&
              q.entries[i].data == f.entries[i].data && q.entries[i].mtime == f.entries[i].mtime &&
              q.entries[i].attrs == f.entries[i].attrs);
    CHECK(describe(f) == "2 files, 1 folder (1.5 KB)");
    CHECK(f.has_files() && f.file_size() == 1502 && !p.has_files());
    Payload one;
    one.entries.push_back({EntryKind::File, "dir/report.pdf", Bytes(10), 0, 0});
    one.entries.push_back({EntryKind::ClipboardFormat, "CF_UNICODETEXT", Bytes{'x', 0, 0, 0}});
    CHECK(describe(one) == "\"report.pdf\", text (14 B)");
}

static void test_compress() {
    Bytes in;
    for (int i = 0; i < 100000; i++) in.push_back((uint8_t)"<td>cell</td>\r\n"[i % 15]);
    Bytes packed, back;
    CHECK(append_zstd(in.data(), in.size(), packed));
    CHECK(zstd_decompress(packed.data(), packed.size(), in.size(), back) && back == in);
    CHECK(packed.size() < in.size());
    CHECK(!zstd_decompress(packed.data(), packed.size(), in.size() - 1, back));
}

static Bytes random_bytes_n(size_t n) {
    Bytes b(n);
    random_bytes(b.data(), n);
    return b;
}

static void test_fit_payload() {
    Payload p;
    p.host = "h";
    p.entries.push_back({EntryKind::ClipboardFormat, "CF_ENHMETAFILE", random_bytes_n(3000)});
    p.entries.push_back({EntryKind::ClipboardFormat, "PowerPoint 14.0 Slides Package", random_bytes_n(3000)});
    p.entries.push_back({EntryKind::ClipboardFormat, "CF_UNICODETEXT", Bytes{'x', 0, 0, 0}});
    p.entries.push_back({EntryKind::ClipboardFormat, "XML Spreadsheet", random_bytes_n(3000)});
    Bytes out;
    std::vector<std::string> dropped;
    CHECK(fit_payload(p, 4000, out, &dropped) && out.size() <= 4000);
    CHECK(dropped.size() == 2 && dropped[0] == "CF_ENHMETAFILE" && dropped[1] == "XML Spreadsheet");
    CHECK(p.entries.size() == 2 && p.entries[0].name == "PowerPoint 14.0 Slides Package");
    CHECK(!fit_payload(p, 10, out, &dropped));  // not even the header fits
    Payload q;
    q.entries.push_back({EntryKind::ClipboardFormat, "Art::GVML ClipFormat", Bytes(10, 1)});
    CHECK(describe(q) == "shapes (10 B)");

    // Files are never dropped; formats are, even important ones.
    Payload f;
    f.entries.push_back({EntryKind::File, "big.bin", random_bytes_n(3000), 0, 0});
    f.entries.push_back({EntryKind::ClipboardFormat, "CF_UNICODETEXT", random_bytes_n(3000)});
    dropped.clear();
    CHECK(fit_payload(f, 3500, out, &dropped) && dropped.size() == 1 && f.entries.size() == 1 &&
          f.entries[0].kind == EntryKind::File);
    CHECK(!fit_payload(f, 2000, out, &dropped) && f.entries.size() == 1);
    Payload two;
    two.entries.push_back({EntryKind::File, "a", random_bytes_n(3000), 0, 0});
    two.entries.push_back({EntryKind::File, "b", random_bytes_n(3000), 0, 0});
    CHECK(!fit_payload(two, 4000, out, &dropped) && two.entries.size() == 2);
}

static void test_valid_path() {
    for (const char* ok : {"a.txt", "dir/sub/file.bin", "Ünïcødé 名前.docx", "console/x", "com10", ".gitignore",
                           "a b"})
        CHECK(valid_relative_path(ok, nullptr));
    for (const char* bad : {"", "/abs", "a//b", "../x", "a/../b", "./a", "C:/x", "c:x", "a\\b", "x/", "nul",
                            "CON.txt", "dir/lpt1", "com1.log", "end.", "end ", "a?b", "a*", "a|b", "<a>",
                            "\"q\"", "tab\there"})
        if (valid_relative_path(bad, nullptr)) {
            printf("  accepted invalid path \"%s\"\n", bad);
            CHECK(false);
        }
    CHECK(!valid_relative_path(std::string(256, 'a'), nullptr));
    CHECK(valid_relative_path(std::string(255, 'a'), nullptr));
}

static std::wstring temp_dir(const wchar_t* name) {
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    return std::wstring(tmp) + name;
}

static bool write_test_file(const std::wstring& path, const Bytes& data) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD n = 0;
    bool ok = data.empty() || WriteFile(f, data.data(), (DWORD)data.size(), &n, nullptr);
    CloseHandle(f);
    return ok;
}

static bool read_test_file(const std::wstring& path, Bytes& out) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    out.assign(GetFileSize(f, nullptr), 0);
    DWORD n = 0;
    bool ok = out.empty() || (ReadFile(f, out.data(), (DWORD)out.size(), &n, nullptr) && n == out.size());
    CloseHandle(f);
    return ok;
}

static const Entry* find_entry(const Payload& p, const std::string& name) {
    for (const auto& e : p.entries)
        if (e.name == name) return &e;
    return nullptr;
}

// Copier reads a folder tree, paster stages it; then the staged files go
// through the clipboard (CF_HDROP) and are read again.
static void test_files_round_trip() {
    std::wstring src = temp_dir(L"nc-test-src"), stage = temp_dir(L"nc-test-stage\\");
    clean_staging(src + L"\\");
    CreateDirectoryW(src.c_str(), nullptr);
    std::wstring top = src + L"\\Proj \u00e9";
    CHECK(CreateDirectoryW(top.c_str(), nullptr));
    CHECK(CreateDirectoryW((top + L"\\sub").c_str(), nullptr));
    CHECK(CreateDirectoryW((top + L"\\empty").c_str(), nullptr));
    Bytes big = random_bytes_n(300000), readme = B("hello");
    CHECK(write_test_file(top + L"\\sub\\data.bin", big));
    CHECK(write_test_file(top + L"\\readme.txt", readme));
    CHECK(write_test_file(top + L"\\zero.txt", {}));
    CHECK(write_test_file(src + L"\\single.txt", B("single")));
    SetFileAttributesW((top + L"\\readme.txt").c_str(), FILE_ATTRIBUTE_READONLY);

    Payload p;
    std::string err;
    int statuses = 0;
    CHECK(add_paths({top, src + L"\\single.txt"}, p, [&](const std::string&) { statuses++; }, &err));
    CHECK(statuses == 4);
    const Entry* e = find_entry(p, "Proj \xc3\xa9/sub/data.bin");
    CHECK(e && e->kind == EntryKind::File && e->data == big && e->mtime != 0);
    e = find_entry(p, "Proj \xc3\xa9/readme.txt");
    CHECK(e && e->data == readme && e->attrs == FILE_ATTRIBUTE_READONLY);
    e = find_entry(p, "Proj \xc3\xa9/empty");
    CHECK(e && e->kind == EntryKind::Directory);
    CHECK(find_entry(p, "Proj \xc3\xa9/zero.txt") && find_entry(p, "single.txt"));
    CHECK(p.entries.size() == 7);
    p.entries.push_back({EntryKind::ClipboardFormat, "CF_UNICODETEXT", Bytes{'x', 0, 0, 0}, 0, 0});

    Payload q;
    CHECK(parse_payload(serialize_payload(p), q));
    std::vector<std::wstring> staged;
    CHECK(stage_files(q, stage, &staged, nullptr, &err));
    CHECK(staged.size() == 2);
    if (staged.size() == 2) {
        CHECK(staged[0].size() > 6 && staged[0].substr(staged[0].size() - 6) == L"Proj \u00e9");
        Bytes got;
        std::wstring dir = staged[0];
        CHECK(read_test_file(dir + L"\\sub\\data.bin", got) && got == big);
        CHECK(read_test_file(dir + L"\\readme.txt", got) && got == readme);
        CHECK(GetFileAttributesW((dir + L"\\readme.txt").c_str()) & FILE_ATTRIBUTE_READONLY);
        CHECK(GetFileAttributesW((dir + L"\\empty").c_str()) & FILE_ATTRIBUTE_DIRECTORY);
        CHECK(read_test_file(staged[1], got) && got == B("single"));
        Bytes zone;
        if (read_test_file(staged[1] + L":Zone.Identifier", zone))
            CHECK(zone == B("[ZoneTransfer]\r\nZoneId=3\r\n"));
        else
            printf("note: alternate data streams not supported here; Zone.Identifier not checked\n");
        // wine has no alternate data streams and creates "name:Zone.Identifier"
        // files instead, which the copier would rightly refuse to send.
        if (GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version"))
            for (const std::wstring& z : {dir + L"\\sub\\data.bin", dir + L"\\readme.txt", dir + L"\\zero.txt"})
                DeleteFileW((z + L":Zone.Identifier").c_str());
        HANDLE f = CreateFileW((dir + L"\\sub\\data.bin").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                               OPEN_EXISTING, 0, nullptr);
        FILETIME ft{};
        GetFileTime(f, nullptr, nullptr, &ft);
        CloseHandle(f);
        const Entry* src_e = find_entry(q, "Proj \xc3\xa9/sub/data.bin");
        CHECK(src_e && (((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime) == src_e->mtime);

        // Through the clipboard as a file copy, then read back as the copier would.
        HWND hwnd = CreateWindowW(L"nc-test", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
        CHECK(write_clipboard(hwnd, q, staged, &err));
        Payload r;
        std::string seen;
        CHECK(read_clipboard(hwnd, r, &seen, &err));
        CHECK(seen.find("CF_HDROP") != std::string::npos && seen.find("Preferred DropEffect") != std::string::npos);
        bool rok = read_clipboard_files(r, nullptr, &err);
        if (!rok) printf("  read files: %s\n", err.c_str());
        CHECK(rok);
        CHECK(r.entries.size() == q.entries.size());
        for (const auto& want : q.entries) {
            const Entry* got_e = find_entry(r, want.name);
            CHECK(got_e && got_e->kind == want.kind && got_e->data == want.data);
        }
        DestroyWindow(hwnd);
    }

    // A second fetch replaces the first; a bad name is refused.
    Payload bad;
    bad.entries.push_back({EntryKind::File, "../evil.txt", B("x"), 0, 0});
    CHECK(!stage_files(bad, stage, &staged, nullptr, &err) && err.find("invalid file name") != std::string::npos);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((stage + L"*").c_str(), &fd);
    int children = 0;
    if (h != INVALID_HANDLE_VALUE) {
        do children += wcscmp(fd.cFileName, L".") && wcscmp(fd.cFileName, L"..");
        while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    CHECK(children == 0);  // previous fetch cleaned up
    Payload text;
    text.entries.push_back({EntryKind::ClipboardFormat, "CF_UNICODETEXT", Bytes{'x', 0, 0, 0}, 0, 0});
    CHECK(stage_files(text, stage, &staged, nullptr, &err) && staged.empty());
    clean_staging(src + L"\\");
    RemoveDirectoryW(src.c_str());
    RemoveDirectoryW(stage.substr(0, stage.size() - 1).c_str());
}

// A minimal source of virtual files, like Outlook or a ZIP folder: a
// descriptor list and contents per index (as stream and as memory).
struct VirtualSource : IDataObject {
    LONG refs = 1;
    UINT cf_desc = RegisterClipboardFormatW(CFSTR_FILEDESCRIPTORW);
    UINT cf_contents = RegisterClipboardFormatW(CFSTR_FILECONTENTS);
    struct Item {
        std::wstring name;
        bool dir;
        Bytes data;
    };
    std::vector<Item> items;

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (iid == IID_IUnknown || iid == IID_IDataObject) {
            *out = this;
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&refs); }
    ULONG STDMETHODCALLTYPE Release() override { return InterlockedDecrement(&refs); }  // stack object
    HRESULT STDMETHODCALLTYPE GetData(FORMATETC* fe, STGMEDIUM* m) override {
        if (fe->cfFormat == cf_desc && (fe->tymed & TYMED_HGLOBAL)) {
            size_t n = sizeof(FILEGROUPDESCRIPTORW) + (items.size() - 1) * sizeof(FILEDESCRIPTORW);
            HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, n);
            auto* g = (FILEGROUPDESCRIPTORW*)GlobalLock(h);
            g->cItems = (UINT)items.size();
            for (size_t i = 0; i < items.size(); i++) {
                FILEDESCRIPTORW& d = g->fgd[i];
                d.dwFlags = FD_ATTRIBUTES | FD_FILESIZE | FD_WRITESTIME | FD_UNICODE;
                d.dwFileAttributes = items[i].dir ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
                d.nFileSizeLow = (DWORD)items[i].data.size();
                d.ftLastWriteTime.dwLowDateTime = 1234;
                lstrcpynW(d.cFileName, items[i].name.c_str(), MAX_PATH);
            }
            GlobalUnlock(h);
            m->tymed = TYMED_HGLOBAL;
            m->hGlobal = h;
            m->pUnkForRelease = nullptr;
            return S_OK;
        }
        if (fe->cfFormat == cf_contents && fe->lindex >= 0 && (size_t)fe->lindex < items.size() &&
            !items[fe->lindex].dir) {
            const Bytes& d = items[fe->lindex].data;
            // Padding, as GlobalSize may report more than the file size.
            HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, d.size() + 16);
            memcpy(GlobalLock(h), d.data(), d.size());
            GlobalUnlock(h);
            m->pUnkForRelease = nullptr;
            if (fe->lindex % 2 == 0 && (fe->tymed & TYMED_ISTREAM)) {
                IStream* s = nullptr;
                CreateStreamOnHGlobal(h, TRUE, &s);
                ULARGE_INTEGER size;
                size.QuadPart = d.size();
                s->SetSize(size);
                LARGE_INTEGER end;
                end.QuadPart = (LONGLONG)d.size();
                s->Seek(end, STREAM_SEEK_SET, nullptr);  // the reader must rewind
                m->tymed = TYMED_ISTREAM;
                m->pstm = s;
            } else {
                m->tymed = TYMED_HGLOBAL;
                m->hGlobal = h;
            }
            return S_OK;
        }
        return DV_E_FORMATETC;
    }
    HRESULT STDMETHODCALLTYPE GetDataHere(FORMATETC*, STGMEDIUM*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE QueryGetData(FORMATETC* fe) override {
        return fe->cfFormat == cf_desc || fe->cfFormat == cf_contents ? S_OK : DV_E_FORMATETC;
    }
    HRESULT STDMETHODCALLTYPE GetCanonicalFormatEtc(FORMATETC*, FORMATETC* out) override {
        out->ptd = nullptr;
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE SetData(FORMATETC*, STGMEDIUM*, BOOL) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE EnumFormatEtc(DWORD dir, IEnumFORMATETC** out) override {
        if (dir != DATADIR_GET) return E_NOTIMPL;
        FORMATETC f[2] = {{(CLIPFORMAT)cf_desc, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL},
                          {(CLIPFORMAT)cf_contents, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL | TYMED_ISTREAM}};
        return SHCreateStdEnumFmtEtc(2, f, out);
    }
    HRESULT STDMETHODCALLTYPE DAdvise(FORMATETC*, DWORD, IAdviseSink*, DWORD*) override {
        return OLE_E_ADVISENOTSUPPORTED;
    }
    HRESULT STDMETHODCALLTYPE DUnadvise(DWORD) override { return OLE_E_ADVISENOTSUPPORTED; }
    HRESULT STDMETHODCALLTYPE EnumDAdvise(IEnumSTATDATA**) override { return OLE_E_ADVISENOTSUPPORTED; }
};

static void test_virtual_files() {
    VirtualSource src;
    Bytes a = random_bytes_n(100000), b = B("second file");
    src.items.push_back({L"Attachments", true, {}});
    src.items.push_back({L"Attachments\\report.pdf", false, a});  // index 1: memory
    src.items.push_back({L"notes.txt", false, b});                 // index 2: stream
    HRESULT hr = OleSetClipboard(&src);
    CHECK(SUCCEEDED(hr));
    Payload p;
    std::string err;
    bool ok = read_clipboard_files(p, nullptr, &err);
    if (!ok) printf("  virtual files: %s\n", err.c_str());
    CHECK(ok);
    CHECK(p.entries.size() == 3);
    const Entry* e = find_entry(p, "Attachments");
    CHECK(e && e->kind == EntryKind::Directory);
    e = find_entry(p, "Attachments/report.pdf");
    CHECK(e && e->kind == EntryKind::File && e->data == a && e->mtime == 1234);
    e = find_entry(p, "notes.txt");
    CHECK(e && e->data == b);
    OleSetClipboard(nullptr);
}

static LRESULT CALLBACK test_wnd_proc(HWND h, UINT m, WPARAM w, LPARAM l) { return DefWindowProcW(h, m, w, l); }

// Writes Office-style formats to the real clipboard and reads them back.
static void test_clipboard_round_trip() {
    WNDCLASSW wc{};
    wc.lpfnWndProc = test_wnd_proc;
    wc.lpszClassName = L"nc-test";
    RegisterClassW(&wc);
    HWND hwnd = CreateWindowW(L"nc-test", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    CHECK(hwnd != nullptr);

    // A real EMF.
    HDC dc = CreateEnhMetaFileW(nullptr, nullptr, nullptr, nullptr);
    Rectangle(dc, 10, 10, 200, 100);
    HENHMETAFILE emf = CloseEnhMetaFile(dc);
    Bytes emf_bytes(GetEnhMetaFileBits(emf, 0, nullptr));
    GetEnhMetaFileBits(emf, (UINT)emf_bytes.size(), emf_bytes.data());
    DeleteEnhMetaFile(emf);

    // A real PNG (from a 2x2 DIB).
    Bytes dib(sizeof(BITMAPINFOHEADER) + 8 * 2), png;
    BITMAPINFOHEADER bih{};
    bih.biSize = sizeof bih;
    bih.biWidth = 2;
    bih.biHeight = 2;
    bih.biPlanes = 1;
    bih.biBitCount = 24;
    memcpy(dib.data(), &bih, sizeof bih);
    std::string err;
    CHECK(dib_to_png(dib, png, &err));

    Payload p;
    p.entries.push_back({EntryKind::ClipboardFormat, "PowerPoint 14.0 Slides Package", random_bytes_n(5000)});
    p.entries.push_back({EntryKind::ClipboardFormat, "Art::GVML ClipFormat", random_bytes_n(4000)});
    p.entries.push_back({EntryKind::ClipboardFormat, "Biff12", random_bytes_n(3000)});
    p.entries.push_back({EntryKind::ClipboardFormat, "XML Spreadsheet", B("<?xml version=\"1.0\"?>")});
    p.entries.push_back({EntryKind::ClipboardFormat, "HTML Format", Bytes{'<', 'b', '>', 0}});
    p.entries.push_back({EntryKind::ClipboardFormat, "Rich Text Format", Bytes{'{', '\\', 'r', 't', 'f', '}', 0}});
    p.entries.push_back({EntryKind::ClipboardFormat, "CF_UNICODETEXT", Bytes{'h', 0, 'i', 0, 0, 0}});
    p.entries.push_back({EntryKind::ClipboardFormat, "PNG", png});
    p.entries.push_back({EntryKind::ClipboardFormat, "CF_ENHMETAFILE", emf_bytes});
    p.entries.push_back({EntryKind::ClipboardFormat, "Embed Source", Bytes(10, 1)});  // not allowed
    CHECK(write_clipboard(hwnd, p, {}, &err));

    Payload q;
    std::string seen;
    CHECK(read_clipboard(hwnd, q, &seen, &err));
    printf("clipboard after write: %s\n", seen.c_str());
    CHECK(seen.find("Embed Source") == std::string::npos);
    CHECK(seen.find("CF_DIB") != std::string::npos);  // set along with PNG
    for (const auto& e : p.entries) {
        if (!find_format(e.name)) continue;
        const Entry* got = nullptr;
        for (const auto& g : q.entries)
            if (g.name == e.name) got = &g;
        bool same = got && got->data == e.data;
        if (!same) printf("  round trip mismatch for \"%s\"\n", e.name.c_str());
        CHECK(same);
    }
    CHECK(q.entries.size() == p.entries.size() - 1);
    DestroyWindow(hwnd);
}

static void test_mode_config() {
    // Use a fresh temporary INI, never the real configuration next to the exe.
    wchar_t path[MAX_PATH];
    if (!GetTempFileNameW(temp_dir(L"").c_str(), L"nct", 0, path)) {
        CHECK(false);
        return;
    }
    Config cfg;
    CHECK(load_config(cfg, path));
    CHECK(cfg.mode == Mode::Unset);
    const wchar_t* section = L"net-clipboard";
    CHECK(WritePrivateProfileStringW(section, L"hotkey", L"Ctrl+F7", path));
    CHECK(WritePrivateProfileStringW(section, L"mode", L"copier", path));
    CHECK(load_config(cfg, path));
    CHECK(cfg.mode == Mode::Copier && cfg.send_hotkey == L"Ctrl+F7" && cfg.fetch_hotkey == kDefaultFetchHotkey);
    CHECK(WritePrivateProfileStringW(section, L"mode", L"paster", path));
    CHECK(load_config(cfg, path));
    CHECK(cfg.mode == Mode::Paster && cfg.send_hotkey == kDefaultSendHotkey && cfg.fetch_hotkey == L"Ctrl+F7");
    CHECK(WritePrivateProfileStringW(section, L"mode", L"both", path));
    CHECK(load_config(cfg, path));
    CHECK(cfg.mode == Mode::Both && cfg.send_hotkey == kDefaultSendHotkey && cfg.fetch_hotkey == kDefaultFetchHotkey);
    cfg.send_hotkey = L"Alt+F8";
    cfg.fetch_hotkey = L"Alt+F9";
    CHECK(save_config(cfg, path));
    CHECK(load_config(cfg, path));
    CHECK(cfg.mode == Mode::Both && cfg.send_hotkey == L"Alt+F8" && cfg.fetch_hotkey == L"Alt+F9");
    CHECK(WritePrivateProfileStringW(section, L"mode", L"copier", path));
    CHECK(load_config(cfg, path));
    CHECK(cfg.send_hotkey == L"Alt+F8");  // Explicit setting wins over legacy hotkey.
    for (auto value : {L"old", L""}) {
        CHECK(WritePrivateProfileStringW(section, L"username", value, path));
        CHECK(!load_config(cfg, path));
        CHECK(!cfg.complete());
    }
    CHECK(DeleteFileW(path));
}

static void test_hotkey() {
    CHECK(!hotkey_conflict(Mode::Both, kDefaultSendHotkey, kDefaultFetchHotkey));
    CHECK(hotkey_conflict(Mode::Both, L"Ctrl+Alt+C", L" alt + Control + c "));
    CHECK(hotkey_conflict(Mode::Both, L"Control+V", L"Alt+F8"));
    CHECK(hotkey_conflict(Mode::Both, L"Alt+F8", L"Ctrl+V"));
    CHECK(hotkey_conflict(Mode::Paster, L"", L"Control+V"));
    CHECK(!hotkey_conflict(Mode::Paster, L"Ctrl+V", L"Ctrl+F8"));
    CHECK(!hotkey_conflict(Mode::Copier, L"Ctrl+F8", L"Ctrl+F8"));
    UINT m, vk;
    CHECK(parse_hotkey(L"Ctrl+Alt+Shift+V", &m, &vk) && m == (MOD_CONTROL | MOD_ALT | MOD_SHIFT) && vk == 'V');
    CHECK(parse_hotkey(L" win + f12 ", &m, &vk) && m == MOD_WIN && vk == VK_F12);
    CHECK(parse_hotkey(L"Ctrl+9", &m, &vk) && vk == '9');
    CHECK(parse_hotkey(L"Shift+PageDown", &m, &vk) && vk == VK_NEXT);
    CHECK(!parse_hotkey(L"V", &m, &vk));
    CHECK(!parse_hotkey(L"Ctrl+", &m, &vk));
    CHECK(!parse_hotkey(L"Ctrl+V+Alt", &m, &vk));
    CHECK(!parse_hotkey(L"Ctrl+F25", &m, &vk));
    CHECK(!parse_hotkey(L"Ctrl+Alt", &m, &vk));
    CHECK(!parse_hotkey(L"", &m, &vk));
}

static void test_url() {
    Bytes id(32, 0xab);
    std::wstring want = L"https://h:8443/x/v1/clip/" + std::wstring(64, L'a');
    for (size_t i = 0; i < 64; i += 2) want[want.size() - 64 + i + 1] = L'b';
    CHECK(clip_url(L"https://h:8443/x/", id) == want);
    CHECK(clip_url(L"https://h:8443/x", id) == want);
}

static void test_dpapi() {
    Keys k{Bytes(32, 1), Bytes(32, 2)}, k2;
    std::string hex;
    CHECK(protect_keys(k, hex));
    CHECK(unprotect_keys(hex, k2) && k2.id == k.id && k2.key == k.key);
    CHECK(!unprotect_keys("00", k2));
}

static void test_image() {
    // 3x2 24-bit bottom-up DIB.
    const int w = 3, h = 2, stride = 12;
    Bytes dib(sizeof(BITMAPINFOHEADER) + stride * h);
    BITMAPINFOHEADER bih{};
    bih.biSize = sizeof bih;
    bih.biWidth = w;
    bih.biHeight = h;
    bih.biPlanes = 1;
    bih.biBitCount = 24;
    bih.biCompression = BI_RGB;
    bih.biSizeImage = stride * h;
    memcpy(dib.data(), &bih, sizeof bih);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            for (int c = 0; c < 3; c++) dib[sizeof bih + y * stride + x * 3 + c] = (uint8_t)(40 * x + 100 * y + c);
    Bytes png, back;
    std::string err;
    bool ok = dib_to_png(dib, png, &err);
    if (!ok) printf("dib_to_png: %s\n", err.c_str());
    CHECK(ok && png.size() > 8 && memcmp(png.data(), "\x89PNG", 4) == 0);
    ok = ok && png_to_dib(png, back, &err);
    if (!ok) printf("png_to_dib: %s\n", err.c_str());
    CHECK(ok && back == dib);
    if (ok && back != dib) {
        printf("png %zu bytes; dib %zu vs %zu bytes\n", png.size(), dib.size(), back.size());
        for (size_t i = 0; i < dib.size() && i < back.size(); i++)
            if (dib[i] != back[i]) printf("  [%zu] %02x != %02x\n", i, dib[i], back[i]);
    }
}

static void test_upload_guard() {
    // In paster mode no upload may leave the process, whatever the URL.
    net_lock_mode(Mode::Paster);
    net_lock_mode(Mode::Copier);  // must be ignored
    net_lock_mode(Mode::Both);    // must also be ignored
    CHECK(net_locked_mode() == Mode::Paster);
    Job job{};
    job.action = Action::Send;
    bool started = false;
    run_job(&job, [&](const std::string&) { started = true; });
    CHECK(!started && !job.ok && job.err.find("refused") != std::string::npos);
    std::string err;
    ProxyOptions direct;
    direct.mode = ProxyMode::None;
    CHECK(net_put_clip(direct, L"http://127.0.0.1:1/v1/clip/x", B("data"), &err) == NetStatus::Failed);
    CHECK(err.find("refused") != std::string::npos);
}

static void test_proxy_address() {
    std::wstring out;
    CHECK(normalize_proxy_address(L" proxy.corp:8080 ", out) && out == L"proxy.corp:8080");
    CHECK(normalize_proxy_address(L"http://10.0.0.1:3128/", out) && out == L"10.0.0.1:3128");
    CHECK(!normalize_proxy_address(L"proxy.corp", out));
    CHECK(!normalize_proxy_address(L"proxy.corp:", out));
    CHECK(!normalize_proxy_address(L":8080", out));
    CHECK(!normalize_proxy_address(L"proxy.corp:99999", out));
    CHECK(!normalize_proxy_address(L"user@proxy:80", out));
    CHECK(!normalize_proxy_address(L"proxy corp:80", out));
}

static void test_redact() {
    std::string id(64, 'a');
    std::string raw = "PUT /v1/clip/" + id + " HTTP/1.1\r\n"
                      "Proxy-Authorization: NTLM TlRMTVNTUAADAAAAGAAYAH\r\n"
                      "proxy-authenticate: Negotiate\r\n"
                      "Content-Length: 80\r\n\r\n";
    std::string r = redact_headers(raw);
    CHECK(r.find(id) == std::string::npos);
    CHECK(r.find("/v1/clip/aaaaaaaa... HTTP/1.1") != std::string::npos);
    CHECK(r.find("TlRM") == std::string::npos);
    CHECK(r.find("Proxy-Authorization: NTLM <redacted 22 chars>") != std::string::npos);
    CHECK(r.find("proxy-authenticate: Negotiate\r\n") != std::string::npos);
    CHECK(r.find("Content-Length: 80\r\n") != std::string::npos);
    std::string longer(65, 'b');  // not an ID
    CHECK(redact_headers(longer) == longer);
    CHECK(redact_headers("lOCATION:\t//user:secret@example.com/path?token=private#more\r\n") ==
          "lOCATION:\t//example.com/path\r\n");
}

static void test_interception_message() {
    const auto missing = std::wstring::npos;
    for (const auto& server : {L"https://example.com", L"https://example.com/", L"http://example.com:8080/"}) {
        auto msg = interception_message(server, {403, ""});
        CHECK(msg.find(L"HTTP 403 Forbidden") != missing);
        CHECK(msg.find(L"Redirected to") == missing && msg.find(L"reverse proxy") == missing);
        CHECK(msg.find(L"confirm access") < msg.find(L"Check that the server URL"));
        CHECK(msg.find(L"Check that the server URL is correct.") != missing);
    }
    auto msg = interception_message(L"http://example.com/netclip", {302, "https://example.com.other/login?x=secret"});
    CHECK(msg.find(L"Redirected to: https://example.com.other/login") != missing);
    CHECK(msg.find(L"secret") == missing && msg.find(L"require HTTPS") == missing);
    CHECK(msg.find(L"reverse proxy") != missing);

    std::string id(64, 'a');
    msg = interception_message(L"http://example.com:80/netclip/",
                               {301, "https://EXAMPLE.com/v1/clip/" + id + "/info?token=private#secret"});
    CHECK(msg.find(L"HTTP 301 Moved Permanently") != missing);
    CHECK(msg.find(L"aaaaaaaa.../info") != missing && msg.find(from_utf8(id)) == missing);
    CHECK(msg.find(L"private") == missing && msg.find(L"secret") == missing);
    CHECK(msg.find(L"confirm access") < msg.find(L"require HTTPS"));
    CHECK(msg.find(L"reverse proxy") == missing);
    CHECK(msg.find(L"server URL to https://example.com/netclip/") != missing);
    msg = interception_message(L"http://example.com/", {308, "https://example.com:8443/other"});
    CHECK(msg.find(L"server URL to https://example.com:8443/") != missing);
    msg = interception_message(L"http://example.com", {301, "https://example.com/other"});
    CHECK(msg.find(L"require HTTPS") != missing && msg.find(L"reverse proxy") == missing);
    msg = interception_message(L"http://example.com/", {302, ""});
    CHECK(msg.find(L"Redirected to") == missing && msg.find(L"require HTTPS") == missing);
    msg = interception_message(L"https://example.com/", {307, "https://example.com/other"});
    CHECK(msg.find(L"require HTTPS") == missing && msg.find(L"reverse proxy") == missing);
    msg = interception_message(L"https://example.com/", {302, "/warning?token=private"});
    CHECK(msg.find(L"Redirected to: /warning") != missing && msg.find(L"private") == missing);
    CHECK(msg.find(L"require HTTPS") == missing);
    msg = interception_message(L"http://example.com/", {302, "https://example.com:secret@other.example/confirm"});
    CHECK(msg.find(L"secret") == missing && msg.find(L"require HTTPS") == missing);
    CHECK(msg.find(L"Redirected to: https://other.example/confirm") != missing);
    msg = interception_message(L"https://example.com/netclip/", {599, ""});
    CHECK(msg.find(L"HTTP 599)") != missing && msg.find(L"reverse proxy") != missing);
}

static void e2e_round_trip(const ProxyOptions& proxy, const std::wstring& server) {
    Keys k;
    std::string err;
    Bytes rnd(8);
    random_bytes(rnd.data(), rnd.size());
    CHECK(derive_keys(L"e2e-" + from_utf8(hex_encode(rnd)), k, &err));
    std::wstring url = clip_url(server, k.id);
    Bytes blob, got;
    CHECK(net_get_clip(proxy, url, got, &err) == NetStatus::NotFound);
    Payload p;
    p.created_unix_ms = now_unix_ms();
    p.host = "e2e";
    p.entries.push_back({EntryKind::ClipboardFormat, "CF_UNICODETEXT", Bytes{'o', 0, 'k', 0, 0, 0}});
    CHECK(encode_clip(k, p, blob, &err));
    bool ok = net_put_clip(proxy, url, blob, &err) == NetStatus::Ok;
    if (!ok) printf("put: %s\n", err.c_str());
    CHECK(ok);
    ClipInfo info;
    CHECK(net_get_info(proxy, url, k, info, &err) == NetStatus::Ok);
    CHECK(info.host == p.host && info.has_string() && !info.has_files());
    int calls = 0;
    uint64_t last_total = 0;
    ok = net_get_clip(proxy, url, got, &err, [&](uint64_t, uint64_t total) {
             calls++;
             last_total = total;
         }) == NetStatus::Ok;
    if (!ok) printf("get: %s\n", err.c_str());
    CHECK(ok && got == blob);
    CHECK(calls >= 1 && last_total == blob.size());
    Payload q;
    CHECK(decode_clip(k, got, q, &err) && q.entries.size() == 1 &&
          q.entries[0].data == p.entries[0].data);
}

// addr is the server's host:port. The second pass uses the server itself as
// a manual HTTP proxy for a fictitious host: Go's server accepts the
// absolute-form request line that a client sends to a proxy.
// intercept_addr is a server that answers like an intercepting proxy
// (client/tests/intercept_server.py): a 302 to an HTML page.
static void e2e_intercepted(const std::wstring& intercept_addr) {
    ProxyOptions direct;
    direct.mode = ProxyMode::None;
    Keys k{Bytes(32, 1), Bytes(32, 2)};
    std::wstring url = clip_url(L"http://" + intercept_addr, k.id);
    Bytes got;
    std::string err;
    Interception get, put;
    CHECK(net_get_clip(direct, url, got, &err, nullptr, &get) == NetStatus::Intercepted);
    CHECK(get.status == 302 && get.location.find("/warning") != std::string::npos);
    CHECK(err.find("HTTP 302") != std::string::npos);
    CHECK(net_put_clip(direct, url, B("data"), &err, &put) == NetStatus::Intercepted);
    CHECK(put.status == 302 && put.location == get.location);
    Job job{};
    job.action = Action::Info;
    job.server = L"http://" + intercept_addr;
    job.proxy = direct;
    job.keys = k;
    run_job(&job, [](const std::string&) {});
    CHECK(!job.ok && job.intercepted.status == 302);
    auto msg = interception_message(job.server, job.intercepted);
    CHECK(msg.find(L"HTTP 302 Found") != std::wstring::npos && msg.find(L"/warning") != std::wstring::npos);
    CHECK(msg.find(L"private-test-token") == std::wstring::npos);
    printf("intercepted as expected: %s\n", err.c_str());
}

static void e2e(const std::wstring& addr) {
    net_lock_mode(Mode::Both);
    ProxyOptions direct;
    direct.mode = ProxyMode::None;
    e2e_round_trip(direct, L"http://" + addr);
    // The server's own limit (default 32 MB), reported precisely.
    std::string err;
    Keys k{Bytes(32, 3), Bytes(32, 4)};
    CHECK(net_put_clip(direct, clip_url(L"http://" + addr, k.id), Bytes(33u << 20, 7), &err) == NetStatus::Failed);
    printf("oversized upload: %s\n", err.c_str());
    CHECK(err.find("-max-clip") != std::string::npos);
    ProxyOptions manual;
    manual.mode = ProxyMode::Manual;
    manual.address = addr;
    e2e_round_trip(manual, L"http://net-clipboard.invalid");
}

// Paired with e2e.py. Use actual Win32 wide filenames in both directions.
static void interop(const std::wstring& op, const std::wstring& addr) {
    bool send = op == L"send";
    bool both = op == L"both" || op == L"both-file";
    net_lock_mode(both ? Mode::Both : send ? Mode::Copier : Mode::Paster);
    ProxyOptions direct;
    direct.mode = ProxyMode::None;
    std::string err;
    Keys keys;
    CHECK(derive_keys(L" 测试 pässword ", keys, &err));
    auto url = clip_url(L"http://" + addr, keys.id);
    Bytes blob, data(100000, 0xab);
    Payload p;
    std::wstring root = temp_dir(L"nc-test-interop\\");
    clean_staging(root);
    if (send) {
        CHECK(net_get_clip(direct, url, blob, &err) == NetStatus::Failed);
        CHECK(err.find("refused") != std::string::npos);
        CreateDirectoryW(root.c_str(), nullptr);
        std::wstring dir = root + L"资料";
        CHECK(CreateDirectoryW(dir.c_str(), nullptr));
        CHECK(write_test_file(dir + L"\\中文演示📊.pptx", data));
        CHECK(add_paths({dir}, p, nullptr, &err));
        const wchar_t msg[] = L"你好\r\n📊";
        auto bytes = reinterpret_cast<const uint8_t*>(msg);
        p.entries.push_back({EntryKind::ClipboardFormat, kTextFormat, Bytes(bytes, bytes + sizeof msg)});
        CHECK(encode_clip(keys, p, blob, &err));
        CHECK(net_put_clip(direct, url, blob, &err) == NetStatus::Ok);
    } else {
        CHECK(net_get_clip(direct, url, blob, &err) == NetStatus::Ok);
        CHECK(decode_clip(keys, blob, p, &err));
        ClipInfo info;
        CHECK(net_get_info(direct, url, keys, info, &err) == NetStatus::Ok);
        CHECK(info.expires > 0);
        if (op == L"binary") {
            CHECK(info.has_string() && !prepare_clipboard(p, &err));
        } else if (op == L"text" || op == L"both") {
            CHECK(info.has_string() && prepare_clipboard(p, &err));
            auto entry = find_entry(p, kTextFormat);
            const wchar_t msg[] = L"你好\n📊";
            CHECK(entry && entry->data.size() == sizeof msg && !memcmp(entry->data.data(), msg, sizeof msg));
            if (op == L"both") {
                // Send back the Windows text, then read our own upload in the same process.
                CHECK(encode_clip(keys, p, blob, &err));
                CHECK(net_put_clip(direct, url, blob, &err) == NetStatus::Ok);
                Bytes got;
                CHECK(net_get_clip(direct, url, got, &err) == NetStatus::Ok && got == blob);
            }
        } else {
            std::vector<std::wstring> top;
            CHECK(stage_files(p, root, &top, nullptr, &err));
            if (op == L"both-file") {
                // Sending a staged file must leave the file available until the next fetch.
                Payload resend;
                CHECK(top.size() == 1 && add_paths(top, resend, nullptr, &err));
                CHECK(encode_clip(keys, resend, blob, &err));
                CHECK(net_put_clip(direct, url, blob, &err) == NetStatus::Ok);
                Bytes got;
                CHECK(!top.empty() && read_test_file(top[0], got) && got == data);
            } else {
                Bytes got;
                CHECK(!top.empty() && read_test_file(top[0] + L"\\中文演示📊.pptx", got) && got == data);
            }
        }
    }
    clean_staging(root);
}

int wmain(int argc, wchar_t** argv) {
    OleInitialize(nullptr);
    if (argc == 4 && wcscmp(argv[1], L"--interop") == 0) {
        interop(argv[2], argv[3]);
    } else if ((argc == 4 || argc == 5) && wcscmp(argv[1], L"--e2e") == 0) {
        log_init(argv[3]);
        e2e(argv[2]);
        if (argc == 5) e2e_intercepted(argv[4]);
    } else if (argc == 1) {
        wchar_t tmp[MAX_PATH];
        GetTempPathW(MAX_PATH, tmp);
        log_init(std::wstring(tmp) + L"net-clipboard-tests.log");
        test_common();
        CHECK(to_utf8(std::wstring(1, wchar_t(0xd800))).empty());
        test_hex();
        test_pbkdf2_hmac();
        test_derive_and_encrypt();
        test_payload();
        test_compress();
        test_fit_payload();
        test_clipboard_round_trip();
        test_valid_path();
        test_files_round_trip();
        test_virtual_files();
        test_mode_config();
        test_hotkey();
        test_url();
        test_dpapi();
        test_image();
        test_upload_guard();
        test_proxy_address();
        test_redact();
        test_interception_message();
    } else {
        printf("usage: tests.exe [--e2e <server host:port> <log file> [<intercepting host:port>]]\n");
        return 2;
    }
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
